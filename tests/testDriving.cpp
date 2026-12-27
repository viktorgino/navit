#include <QSignalSpy>
#include <algorithm>

#include "core/bookmarks_store.h"
#include "core/core_thread.h"
#include "core/geometry.h"
#include "core/navigation.h"
#include "core/router.h"
#include "graphics/gui/drivingstate.h"
#include "graphics/gui/routecontroller.h"
#include "graphics/gui/searchcontroller.h"
#include "gui_fixture.h"
#include "test_parts.h"

/** The whole program while the vehicle drives, with the driving restrictions of the default navit.json */
class TestDriving : public QObject {
    Q_OBJECT

    GuiFixture m_gui;
    Navit *m_navit = nullptr;
    QQuickItem *m_layout = nullptr, *m_search = nullptr, *m_menu = nullptr;
    DrivingState *m_state = nullptr;
    NavitDrivingRestrictionsConfig m_restrictions; /**< The default ones */

    NavitSearchModel *addresses() const { return m_search->findChild<SearchController *>()->addresses(); }
    NavitPOIModel *pois() const { return m_search->findChild<SearchController *>()->pois(); }
    QQuickItem *textField() const { return GuiFixture::findItems(m_search, "TextField").value(0); }

    static QRectF rect(const QQuickItem *item) { return item->mapRectToScene(item->boundingRect()); }

    /** What can be touched, also if the text is only a part of it */
    QQuickItem *findText(const QString &name) const {
        for (QQuickItem *text : GuiFixture::findItems(m_layout, "QQuickText")) {
            if (text->isVisible() && text->property("text").toString() == name) return text;
        }
        return nullptr;
    }

    /** The rows that can be seen, from top to bottom. They have to be complete. */
    QStringList rows(QQuickItem *drawer) const {
        QStringList ret;
        for (QQuickItem *list : GuiFixture::findItems(drawer, "GlanceList")) {
            if (!list->isVisible()) continue;
            const QRectF shown = rect(list);
            QMap<double, QString> found;
            for (QQuickItem *text : GuiFixture::findItems(list, "QQuickText")) {
                /* the name is bold in all lists */
                if (!text->isVisible() || !text->property("font").value<QFont>().bold()) continue;
                const QRectF row = rect(text);
                if (row.bottom() <= shown.top() + 0.5 || row.top() >= shown.bottom() - 0.5) continue;
                if (!shown.contains(row)) ret << "(cut)";
                found[row.top()] = text->property("text").toString();
            }
            ret << found.values();
        }
        return ret;
    }

    /** While the list can be moved the last one can be cut */
    QStringList completeRows(QQuickItem *drawer) const {
        QStringList ret = rows(drawer);
        ret.removeAll("(cut)");
        return ret;
    }

    /** No touch is ignored any more after a change */
    void waitForTheGuard() const { QTest::qWait(450); }

    void drive() {
        QVERIFY(m_navit->setVehicle("Moving"));
        QTRY_VERIFY(m_state->isReduced());
        waitForTheGuard();
    }
    void park() {
        QVERIFY(m_navit->setVehicle("Parked"));
        QTRY_VERIFY(m_navit->getVehicleState().valid && m_navit->getVehicleState().speed < 1);
        QTRY_VERIFY(!m_state->isReduced());
        waitForTheGuard();
    }

    void openSearch() {
        m_layout->setState("searchDrawerOpen");
        QTRY_COMPARE(m_search->x(), 0); /* it is still moving */
    }
    void openMenu() {
        m_layout->setState("menuDrawerOpen");
        QTRY_COMPARE(m_menu->x() + m_menu->width(), m_layout->width());
    }
    /** Nothing can be touched while another page opens */
    bool isBusy() const {
        return std::ranges::any_of(GuiFixture::findItems(m_layout, "StackView"), [](const QQuickItem *view) {
            return view->isVisible() && view->property("busy").toBool();
        });
    }

    /** Click an item as soon as it can be seen and isn't moving any more */
    void clickWhenReady(const std::function<const QQuickItem *()> &find, const QString &name) {
        QRectF last;
        QElapsedTimer rests;
        /* an animation only goes on with the next picture, which can take longer than the time that is waited */
        int pictures = 0;
        QObject context;
        connect(m_gui.window, &QQuickWindow::frameSwapped, &context, [&] { pictures++; });
        const auto is_ready = [&] {
            const QQuickItem *item = find();
            const QRectF now = item ? rect(item) : QRectF();
            if (!item || isBusy() || m_gui.isSettling() || now != last || !rect(m_layout).contains(now)) {
                rests.start();
                pictures = 0;
            }
            last = now;
            m_gui.window->update();
            return rests.elapsed() > 150 && pictures > 3;
        };
        QTRY_VERIFY2(is_ready(), qPrintable(name));
        m_gui.click(find());
    }
    void clickText(const QString &name) {
        clickWhenReady([&] { return findText(name); }, name);
    }
    void clickButton(const QString &name) {
        clickWhenReady([&] { return m_gui.findButton(name); }, name);
    }
    void wheel(const QQuickItem *item) {
        const QPointF position = rect(item).center();
        QWheelEvent event(
            position, m_gui.window->mapToGlobal(position), {}, {0, -1200}, Qt::NoButton, {}, Qt::NoScrollPhase, false);
        static quint64 time = 0;
        event.setTimestamp(time += 1000); /* the list needs it for its speed */
        QCoreApplication::sendEvent(m_gui.window, &event);
        QTest::qWait(100);
    }

    void typeText(const QByteArray &text) const {
        for (const char c : text) QTest::keyClick(m_gui.window, c);
    }

    /** Begin with the name of a town, like somebody who has parked */
    void typeTown(const QByteArray &text) {
        openSearch();
        if (QTest::currentTestFailed()) return;
        m_gui.click(textField());
        QCOMPARE(m_layout->state(), "searchDrawerSearchActive");
        addresses()->setSearchType(NavitSearchModel::SearchCountry);
        addresses()->setSearchQuery("Ger");
        QTRY_VERIFY(addresses()->rowCount() > 0);
        addresses()->select(0);
        QTRY_VERIFY(textField()->hasActiveFocus());
        typeText(text);
        QTRY_VERIFY(addresses()->rowCount() > 0);
    }

    /** Start the navigation, so that there are instructions */
    void navigate() {
        /* no vehicle gets there */
        struct pcoord end = GuiFixture::place(48.0970, 11.4993);
        m_navit->set_destination(&end, "Destination", 1);
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        QVERIFY(QMetaObject::invokeMethod(m_gui.findItem("RoutePreview"), "started"));
        QTRY_VERIFY(m_gui.findItem("Instructions")->isVisible());
    }
    void cancelRoute() {
        m_navit->set_destination(nullptr, nullptr, 0);
        QTRY_COMPARE(m_gui.destinationCount(), 0);
    }

   private slots:
    void initTestCase() {
        const auto write = [this](
                               const QString &name, double south, int fast, int slow, int lost_from = 0, int lost = 0,
                               int hours = 0) {
            std::vector<PositionRecord> records;
            for (int i = 0; i < fast + slow; i++) {
                PositionRecord record;
                const int step = std::min(i, fast) % 20;
                record.fix = {
                    .coord = {48.1022 - south + 0.00005 * step, 11.503175 - 0.00000625 * step},
                    .speed = i < fast ? 55. : 0.,
                    .direction = 355,
                    .valid = i < lost_from || i >= lost_from + lost,
                    .timestampSecs = 1718966400 + hours * 3600 + i};
                records.push_back(record);
            }
            m_gui.writeTrack(name, records);
        };
        write("moving.nmea", 0, 20, 0);
        /* somewhere else, a slow vehicle would have no position otherwise until it has moved */
        write("parked.nmea", 0.001, 0, 1);
        write("stops.nmea", 0, 30, 1000);
        write("gap.nmea", 0, 30, 1000, 30, 1);
        write("tunnel.nmea", 0, 1000, 0, 30, 970);
        write("evening.nmea", 0, 20, 0, 0, 0, 12);
        m_gui.start([this](QJsonObject &config) {
            QJsonArray vehicles;
            for (const char *name : {"Parked", "Moving", "Stops", "Gap", "Tunnel", "Evening"}) {
                vehicles.append(QJsonObject{
                    {"name", name},
                    {"enabled", true},
                    {"active", vehicles.isEmpty() ? 1 : 0},
                    {"profilename", "car"},
                    {"source", "file:" + m_gui.dir.filePath(QString(name).toLower() + ".nmea")},
                    {"interval", 50},
                    {"follow", 1},
                });
            }
            /* there never is a position */
            vehicles.append(QJsonObject{
                {"name", "Unknown"},
                {"enabled", true},
                {"profilename", "car"},
                {"source", "file:" + m_gui.dir.filePath("missing.nmea")}});
            config["vehicle"] = vehicles;
            /* what everybody gets who changes nothing */
            QFile file(NAVIT_TEST_CONFIG_DIR "/navit.json");
            QVERIFY(file.open(QIODevice::ReadOnly));
            config["driving_restrictions"] =
                QJsonDocument::fromJson(file.readAll()).object().value("driving_restrictions");
            QVERIFY(config["driving_restrictions"].isObject());
        });
        if (QTest::currentTestFailed()) return;
        m_navit = m_gui.navit.get();
        m_layout = m_gui.layout;
        m_search = m_gui.findItem("SearchDrawer");
        m_menu = m_gui.findItem("MenuDrawer");
        m_state = m_layout->findChild<DrivingState *>();
        QVERIFY(m_state && m_search && m_menu);

        BookmarksStore &places = m_navit->getBookmarks();
        for (int i = 1; i <= 12; i++) {
            places.addRecent({QString("Recent %1").arg(i), {48.1000 + 0.0002 * i, 11.5010}});
            places.addFavourite({QString("Favourite %1").arg(i), {48.1000 + 0.0002 * i, 11.5020}});
        }
        /* they are there when the search is opened for the first time */
        openSearch();
        QTRY_VERIFY(findText("Recent 12"));
    }

    void init() {
        m_gui.window->resize(800, 480);
        QTRY_COMPARE(m_layout->size().toSize(), QSize(800, 480));
        QVERIFY(QMetaObject::invokeMethod(m_menu, "close"));
        QVERIFY(QMetaObject::invokeMethod(m_search, "close"));
        m_layout->setState("");
        park();
        addresses()->reset();
    }

    /** Only the state is told, and not each position */
    void tellsWhenItChanges() {
        QVERIFY(m_state->hasPassengerOverride());
        QSignalSpy changed(m_state, SIGNAL(reducedChanged()));
        int positions = 0;
        QObject receiver;
        connect(&m_navit->getSignals(), &NavitSignals::vehicleMoved, &receiver, [&] { positions++; });
        QVERIFY(m_navit->setVehicle("Moving"));
        QTRY_VERIFY(positions > 60);
        QVERIFY(m_state->isReduced());
        QCOMPARE(changed.size(), 1);

        /* another source knows nothing about it */
        QVERIFY(m_navit->setVehicle("Unknown"));
        QTRY_VERIFY(!m_state->isReduced());
        QTest::qWait(600);
        QCOMPARE(changed.size(), 2);
    }

    /** With the real time: there is no position any more that could tell it */
    void endsWhenTheVehicleHasStopped_data() {
        QTest::addColumn<QString>("vehicle");
        QTest::newRow("position is always known") << "Stops";
        QTest::newRow("position was lost for a moment") << "Gap";
    }
    void endsWhenTheVehicleHasStopped() {
        QFETCH(QString, vehicle);
        QVERIFY(m_navit->setVehicle(vehicle));
        QTRY_VERIFY(m_state->isReduced());
        QTRY_COMPARE(m_navit->getVehicleState().speed, 0);
        QElapsedTimer timer;
        timer.start();
        QTRY_VERIFY_WITH_TIMEOUT(!m_state->isReduced(), 20000);
        QVERIFY2(timer.elapsed() > 7000, qPrintable(QString::number(timer.elapsed())));
        QVERIFY(m_navit->getVehicleState().valid);
    }

    /** It isn't known that the vehicle has stopped, but the core says that its speed is 0 */
    void goesOnInATunnel() {
        QVERIFY(m_navit->setVehicle("Tunnel"));
        QTRY_VERIFY(m_state->isReduced());
        QTRY_VERIFY(!m_navit->getVehicleState().valid);
        QCOMPARE(m_navit->getVehicleState().speed, 0);
        QTest::qWait(DrivingMonitor::stopTime.count() + 1000);
        QVERIFY(m_state->isReduced());
    }

    /** The last destinations and the first bookmarks can be chosen, but the lists are short */
    void showsShortLists() {
        openSearch();
        drive();
        if (QTest::currentTestFailed()) return;
        QStringList shown = rows(m_search);
        QVERIFY2(shown.size() >= 2 && shown.size() <= 6, qPrintable(shown.join(", ")));
        for (int i = 0; i < shown.size(); i++) QCOMPARE(shown[i], QString("Recent %1").arg(12 - i));
        wheel(findText("Recent 12"));
        QCOMPARE(rows(m_search), shown);

        clickText("Favourites");
        QTRY_VERIFY(findText("Favourite 1"));
        shown = rows(m_search);
        QVERIFY2(shown.size() >= 2 && shown.size() <= 6, qPrintable(shown.join(", ")));
        for (int i = 0; i < shown.size(); i++) QCOMPARE(shown[i], QString("Favourite %1").arg(i + 1));

        /* six on a larger screen, and not more */
        m_gui.window->resize(1600, 1200);
        QTRY_COMPARE(rows(m_search).size(), 6);
        m_gui.window->resize(800, 480);
        QTRY_COMPARE(rows(m_search), shown);

        clickText("Favourite 2");
        QTRY_COMPARE(m_gui.destinationCount(), 1);
        QCOMPARE(m_navit->get_route()->destinationDescription(0), "Favourite 2");
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        clickButton("Start");
        QTRY_VERIFY(m_gui.findItem("Instructions")->isVisible());
        cancelRoute();
    }

    /** The driver only chooses a place, everything else is for later */
    void hasNoMenusWhileDriving() {
        openSearch();
        QQuickItem *list = m_gui.findItem("SearchPlacesList");
        QVERIFY(list);
        QObject *menu = nullptr;
        for (QObject *object : list->findChildren<QObject *>()) {
            if (object->inherits("QQuickMenu")) menu = object;
        }
        QVERIFY(menu);
        const auto button = [&] {
            const QQuickItem *row = GuiFixture::findItems(list, "PlaceRow").value(0);
            return row ? GuiFixture::findItems(const_cast<QQuickItem *>(row), "QQuickMouseArea").last() : nullptr;
        };
        clickWhenReady(button, "menu");
        QTRY_VERIFY(menu->property("opened").toBool());

        /* the vehicle starts while it is open */
        drive();
        if (QTest::currentTestFailed()) return;
        QTRY_VERIFY(!menu->property("visible").toBool());
        QVERIFY(!button()->isVisible());
        QQuickItem *row = findText("Recent 12");
        QVERIFY(row);
        m_gui.click(row, Qt::RightButton);
        QTest::qWait(50);
        QVERIFY(!menu->property("visible").toBool());
        QCOMPARE(m_gui.destinationCount(), 0);

        /* a finger that stays on the entry for a moment too long has chosen it as well, the vehicle may be there at
         * once */
        QSignalSpy added(m_layout->findChild<RouteController *>(), SIGNAL(destinationAdded(QString, QPoint)));
        const QPoint finger = rect(row).center().toPoint();
        QTest::mousePress(m_gui.window, Qt::LeftButton, {}, finger);
        QTest::qWait(1000);
        QVERIFY(!menu->property("visible").toBool());
        QTest::mouseRelease(m_gui.window, Qt::LeftButton, {}, finger);
        QTRY_COMPARE(added.size(), 1);
        QCOMPARE(added[0][0].toString(), "Recent 12");
        cancelRoute();
    }

    /** The distances are the ones from the vehicle, which moves */
    void updatesTheDistances() {
        auto *controller = m_search->findChild<SearchController *>();
        NavitPlacesModel *recents = controller->recents(), *favourites = controller->favourites();
        const auto distance_of = [](const NavitPlacesModel *model) {
            return model->data(model->index(0, 0), NavitPlacesModel::DistanceRole).toString();
        };
        const auto distance = [&] { return distance_of(recents); };
        favourites->updateDistances();
        const QString before = distance_of(favourites);
        openSearch();
        QTRY_COMPARE(distance(), "200 m");
        QVERIFY(m_navit->setVehicle("Evening")); /* it is closer */
        const QStringList closer = {"160 m", "170 m", "180 m"};
        QTRY_VERIFY_WITH_TIMEOUT(closer.contains(distance()), 10000);

        Navigation *navigation = m_navit->get_navigation();
        navigation->setImperial(true);
        const QString feet = distance();
        navigation->setImperial(false);
        QVERIFY2(feet.startsWith('5') && feet.endsWith("0 ft"), qPrintable(feet));

        /* only what can be seen was updated, and nobody waits for the other tab */
        QVERIFY(!before.isEmpty());
        QCOMPARE(distance_of(favourites), before);
        clickText("Favourites");
        QVERIFY2(distance_of(favourites) != before, qPrintable(before));
        clickText("Recent");
    }

    /** The list was somewhere else when the vehicle started */
    void beginsWithTheFirstEntry() {
        openSearch();
        const QStringList before = completeRows(m_search);
        QVERIFY(!before.isEmpty());
        wheel(findText(before[0]));
        QTRY_VERIFY(completeRows(m_search) != before); /* with the next picture */
        drive();
        if (QTest::currentTestFailed()) return;
        QCOMPARE(rows(m_search).value(0), before.value(0));
        park();
        QVERIFY(m_layout->state() == "searchDrawerOpen");
        wheel(findText(before.value(0)));
        QTRY_VERIFY(completeRows(m_search).value(0) != before.value(0));
    }

    /** The map has another order, and the driver can't scroll */
    void showsTheBestResultsFirst() {
        const auto values = [&](int role) {
            QVariantList ret;
            for (int i = 0; i < addresses()->rowCount(); i++) ret << addresses()->data(addresses()->index(i, 0), role);
            return ret;
        };
        const auto nearest_first = [&] {
            return std::ranges::is_sorted(
                values(NavitSearchModel::MetersRole), {}, [](const QVariant &value) { return value.toInt(); });
        };
        typeTown("Al");
        if (QTest::currentTestFailed()) return;
        QTRY_COMPARE(addresses()->rowCount(), 3);
        QVERIFY(!nearest_first());
        drive();
        if (QTest::currentTestFailed()) return;
        QVERIFY(nearest_first());
        /* they were found after the vehicle had started, and a finger may be on its way */
        QSignalSpy moved(m_search, SIGNAL(entriesMoved()));
        addresses()->setSearchQuery("Alpha");
        QTRY_COMPARE(moved.size(), 1);
        QCOMPARE(
            values(NavitSearchModel::NameRole), QVariantList({"Alphastadt", "Alphaville", "Alphastadt (Altstadt)"}));
        const QString town = addresses()->property("town").toString();
        m_gui.click(findText("Alphaville"));
        QCOMPARE(addresses()->property("town").toString(), town);
        waitForTheGuard();
        clickText("Alphaville");
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        QVERIFY(m_navit->get_route()->destinationDescription(0).contains("Alphaville"));
        cancelRoute();
    }

    void findsPetrolStations() {
        drive();
        openSearch();
        clickButton("gasoline_pump");
        QTRY_COMPARE(pois()->rowCount(), 1);
        QTRY_VERIFY(findText("Tankstelle Nord"));
        QVERIFY(!findText("More when parked")); /* that is all */
        /* the vehicle may be there at once */
        QSignalSpy added(m_layout->findChild<RouteController *>(), SIGNAL(destinationAdded(QString, QPoint)));
        clickText("Tankstelle Nord");
        QTRY_COMPARE(added.size(), 1);
        /* the search begins with the last destinations again */
        openSearch();
        QTRY_VERIFY(findText("Recent 12"));
        QCOMPARE(m_search->state(), "");
        cancelRoute();
    }

    /** The vehicle starts while somebody is typing */
    void keepsWhatWasTyped() {
        typeTown("Al");
        if (QTest::currentTestFailed()) return;
        QCOMPARE(m_search->width(), m_layout->width());
        drive();
        if (QTest::currentTestFailed()) return;
        const auto is_kept = [&] {
            return textField()->property("text").toString() == "Al" && addresses()->getSearchQuery() == "Al" &&
                   addresses()->rowCount() > 0;
        };
        QVERIFY(is_kept());
        QCOMPARE(m_search->width(), m_layout->width() / 2); /* the map can be seen again */
        QVERIFY(!textField()->hasActiveFocus());            /* this closes the keyboard of the system */
        typeText("x");
        QVERIFY(is_kept());
        QVERIFY(findText("Addresses and more when parked"));

        /* it goes on at the same place */
        park();
        QVERIFY(is_kept());
        QCOMPARE(m_search->width(), m_layout->width());
        QVERIFY(!findText("Addresses and more when parked"));
        QTRY_VERIFY(textField()->hasActiveFocus());
        typeText("p");
        QCOMPARE(addresses()->getSearchQuery(), "Alp");
        QTest::keyClick(m_gui.window, Qt::Key_Backspace);

        /* the driver wants to see the map, and goes on later */
        drive();
        clickButton("md-close.svg");
        QCOMPARE(m_layout->state(), "");
        QTRY_VERIFY(!m_search->isVisible() || m_search->x() <= -m_search->width());
        park();
        openSearch();
        QVERIFY(is_kept());
        m_gui.click(textField());
        QTRY_VERIFY(findText("Alphastadt"));

        /* closed by somebody who could have finished it */
        clickButton("md-close.svg");
        QCOMPARE(addresses()->getSearchQuery(), "");
    }

    /** What was found can still be used, and isn't kept then */
    void usesWhatWasFound() {
        typeTown("Al");
        if (QTest::currentTestFailed()) return;
        QTRY_VERIFY(findText("Alphastadt"));
        drive();
        const QStringList shown = rows(m_search);
        QVERIFY(!shown.isEmpty() && shown.size() <= 6);
        /* the street can't be typed, so that this is the destination */
        clickText("Alphastadt");
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        QCOMPARE(m_gui.destinationCount(), 1);
        QVERIFY(m_navit->get_route()->destinationDescription(0).contains("Alphastadt"));
        QCOMPARE(addresses()->property("town").toString(), "");
        QCOMPARE(addresses()->getSearchQuery(), "");
        cancelRoute();
        park();

        /* the vehicle starts when there is a town, but nothing is typed for the street yet */
        typeTown("Al");
        clickText("Alphastadt");
        QTRY_COMPARE(addresses()->property("town").toString(), "Alphastadt");
        QVERIFY(!m_gui.findButton("Navigate to Alphastadt"));
        drive();
        clickButton("Navigate to Alphastadt");
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        QCOMPARE(addresses()->property("town").toString(), "");
        cancelRoute();
    }

    /** It would be in the way, because a touch beside it only closes it */
    void closesTheMenuOfTheAddress() {
        typeTown("Al");
        if (QTest::currentTestFailed()) return;
        clickText("Alphastadt");
        QTRY_COMPARE(addresses()->property("town").toString(), "Alphastadt");
        QObject *menu = nullptr;
        for (QObject *object : m_gui.findButton("md-more.svg")->findChildren<QObject *>()) {
            if (object->inherits("QQuickMenu")) menu = object;
        }
        QVERIFY(menu);
        clickButton("md-more.svg");
        QTRY_VERIFY(menu->property("opened").toBool());
        drive();
        if (QTest::currentTestFailed()) return;
        QTRY_VERIFY(!menu->property("visible").toBool());
        clickButton("Navigate to Alphastadt");
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        cancelRoute();
    }

    /** Nothing tells that something else could happen, only the right button of the mouse shows it on the map */
    void slowTapChoosesAResult() {
        typeTown("Al");
        if (QTest::currentTestFailed()) return;
        QTRY_VERIFY(findText("Alphastadt"));
        waitForTheGuard();
        m_gui.window->grabWindow();
        const QPoint finger = rect(findText("Alphastadt")).center().toPoint();
        QTest::mousePress(m_gui.window, Qt::LeftButton, {}, finger);
        QTest::qWait(1000);
        QCOMPARE(m_layout->state(), "searchDrawerSearchActive");
        QTest::mouseRelease(m_gui.window, Qt::LeftButton, {}, finger);
        QTRY_COMPARE(addresses()->property("town").toString(), "Alphastadt");

        addresses()->reset();
        typeTown("Al");
        if (QTest::currentTestFailed()) return;
        QTRY_VERIFY(findText("Alphastadt"));
        m_gui.click(findText("Alphastadt"), Qt::RightButton);
        QTRY_VERIFY(m_gui.findItem("PlaceSheet")->isVisible());
        QVERIFY(QMetaObject::invokeMethod(m_layout, "closePlace"));
    }

    /** The start page only shows the text, a town that was selected would be a surprise later */
    void keepsOnlyWhatCanBeSeen() {
        typeTown("Al");
        if (QTest::currentTestFailed()) return;
        clickText("Alphastadt");
        QTRY_COMPARE(addresses()->property("town").toString(), "Alphastadt");
        drive();
        clickButton("md-close.svg");
        QCOMPARE(addresses()->property("town").toString(), "");
        QCOMPARE(textField()->property("text").toString(), "Al");
        park();
        QVERIFY(!textField()->hasActiveFocus()); /* the keyboard would come back above the map */
        openSearch();
        m_gui.click(textField());
        QTRY_VERIFY(textField()->hasActiveFocus());
        QTest::keyClick(m_gui.window, Qt::Key_End);
        typeText("p");
        QTRY_VERIFY(findText("Alphaville"));

        /* a street has begun, the town is needed for it */
        clickText("Alphastadt");
        QTRY_COMPARE(addresses()->property("town").toString(), "Alphastadt");
        QTRY_VERIFY(textField()->hasActiveFocus());
        typeText("H");
        drive();
        clickButton("md-close.svg");
        QCOMPARE(addresses()->property("town").toString(), "Alphastadt");
        QCOMPARE(textField()->property("text").toString(), "H");

        /* the driver goes somewhere else, but another stop on the way changes nothing */
        navigate();
        QCOMPARE(addresses()->property("town").toString(), "");
        QCOMPARE(addresses()->getSearchQuery(), "");
        addresses()->setSearchQuery("Al");
        const struct pcoord stop = GuiFixture::place(48.0990, 11.4995);
        m_navit->add_stop({{stop.x, stop.y}, stop.pro}, "Stop", {});
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        QCOMPARE(m_gui.destinationCount(), 2);
        QCOMPARE(addresses()->getSearchQuery(), "Al");
        cancelRoute();
    }

    /** The map shows something else */
    void searchesAroundTheVehicle() {
        typeTown("Al");
        drive();
        if (QTest::currentTestFailed()) return;
        auto *map = m_layout->property("navit1").value<QQuickItem *>();
        map->setProperty("followVehicle", false);
        const auto finished = qScopeGuard([&] { map->setProperty("followVehicle", true); });
        const auto coordinate = [](double lat, double lng) {
            const struct pcoord c = GuiFixture::place(lat, lng);
            return Point2i{c.x, c.y};
        };
        const Point2i elsewhere = coordinate(48.16, 11.6);
        QVERIFY(QMetaObject::invokeMethod(
            map, "showAt", Q_ARG(QPoint, QPoint(elsewhere.x, elsewhere.y)), Q_ARG(QPointF, QPointF(400, 240))));
        QTRY_VERIFY(map_distance(projection_mg, m_gui.view().center(), elsewhere) < 500);

        const Point2i vehicle = coordinate(48.1027, 11.5031);
        const auto check_distance = [&](const QVariant &shown, QPoint place) {
            const double distance = shown.toDouble();
            const double expected = map_distance(projection_mg, vehicle, {place.x(), place.y()});
            QVERIFY2(std::abs(distance - expected) < 200, qPrintable(QString("%1 %2").arg(distance).arg(expected)));
        };
        QSignalSpy place(addresses(), SIGNAL(placeRequested(QPoint, QString)));
        addresses()->setSearchQuery("Alphaville");
        QTRY_COMPARE(addresses()->rowCount(), 1);
        const QVariant distance = addresses()->data(addresses()->index(0, 0), NavitSearchModel::MetersRole);
        addresses()->viewResultOnMap(0);
        check_distance(distance, place.value(0).value(0).toPoint());
        if (QTest::currentTestFailed()) return;

        openSearch();
        clickButton("gasoline_pump");
        QTRY_COMPARE(pois()->rowCount(), 1);
        check_distance(
            pois()->data(pois()->index(0, 0), NavitPOIModel::MetersRole),
            pois()->data(pois()->index(0, 0), NavitPOIModel::CoordinatesRole).toPoint());
    }

    void coversPagesOfTheMenu() {
        navigate();
        if (QTest::currentTestFailed()) return;
        openMenu();
        clickText("Settings");
        clickText("Maps in use");
        QTRY_VERIFY(!rows(m_menu).isEmpty());
        drive();
        if (QTest::currentTestFailed()) return;
        QTRY_VERIFY(findText("Available when parked"));
        QTRY_COMPARE(rows(m_menu), QStringList());
        /* the way back is there, and nothing else can be opened */
        clickButton("md-arrow-back.svg");
        clickButton("md-arrow-back.svg");
        QTRY_VERIFY(findText("Cancel Route"));
        QTest::qWait(500); /* the page is still moving */
        for (const char *name : {"Route Details", "Settings", "Map Rules"})
            QVERIFY2(!findText(name) || !findText(name)->isEnabled(), name);
        for (const char *name : {"Cancel Route", "Show Route", "Display Settings"})
            QVERIFY2(findText(name)->isEnabled(), name);

        /* the instructions come back when the vehicle is parked */
        park();
        clickText("Route Details");
        drive();
        QTRY_VERIFY(findText("Available when parked"));
        park();
        QVERIFY(!findText("Available when parked"));
        clickButton("md-close.svg");
        QCOMPARE(m_layout->state(), "");
        cancelRoute();
    }

    /** Day and night, the overview and the end of the route */
    void keepsWhatADriverNeeds() {
        /* a screen of 7 inches has space for four entries */
        QObject *theme = m_gui.engine->singletonInstance<QObject *>("NavitGUI", "Theme");
        const auto finished = qScopeGuard([&, density = theme->property("density")] {
            theme->setProperty("density", density);
            m_navit->set_layout_by_name("Car-Modern");
        });
        theme->setProperty("density", 5.2);
        navigate();
        drive();
        if (QTest::currentTestFailed()) return;
        openMenu();
        clickText("Display Settings");
        const auto layout = [this] { return m_navit->getCurrentLayout()->getName(); };
        const auto shown_layouts = [this] {
            clickText("Layout");
            const auto is_open = [this] { return !isBusy() && findText("Car-dark"); };
            return QTest::qWaitFor(is_open, 5000) ? rows(m_menu) : QStringList();
        };
        QCOMPARE(layout(), "Car-Modern");
        QCOMPARE(shown_layouts().mid(0, 3), QStringList({"Car-Modern", "Car", "Car-dark"}));
        clickText("Car-dark");
        QTRY_COMPARE(layout(), "Car-dark");
        /* it is noon there, but the next positions don't change it */
        QTest::qWait(500);
        QCOMPARE(layout(), "Car-dark");
        QCOMPARE(m_navit->set_layout_by_name("Car"), 0);
        QCOMPARE(shown_layouts().mid(0, 3), QStringList({"Car", "Car-dark", "Car-Modern"}));
        clickText("Car-Modern");
        QTRY_COMPARE(layout(), "Car-Modern");
        clickButton("md-close.svg");
        QCOMPARE(m_layout->state(), "");

        openMenu();
        clickText("Show Route");
        QCOMPARE(m_layout->state(), "routeOverview");
        QTRY_COMPARE(m_gui.findItem("RoutePreview")->opacity(), 1);
        clickButton("Close");
        QCOMPARE(m_layout->state(), "");

        /* a place on the map */
        QVERIFY(QMetaObject::invokeMethod(
            m_layout, "openPlace", QVariant(QPoint(GuiFixture::place(48.1, 11.5).x, GuiFixture::place(48.1, 11.5).y)),
            QVariant("Somewhere")));
        QVERIFY(m_gui.findItem("PlaceSheet")->isVisible() && m_gui.findButton("Navigate")->isEnabled());
        QVERIFY(QMetaObject::invokeMethod(m_layout, "closePlace"));

        /* the buttons on the map */
        QVERIFY(QMetaObject::invokeMethod(m_gui.findItem("MapControls"), "showControls"));
        QVERIFY(m_gui.findButton("md-add.svg")->isEnabled());

        openMenu();
        clickText("Cancel Route");
        QTRY_COMPARE(m_gui.destinationCount(), 0);
        QCOMPARE(m_layout->state(), "");
    }

    /** Only then, see keepsWhatADriverNeeds() */
    void changesTheLayoutWithTheSun() {
        const auto finished = qScopeGuard([this] { m_navit->set_layout_by_name("Car-Modern"); });
        const auto layout = [this] { return m_navit->getCurrentLayout()->getName(); };
        drive();
        if (QTest::currentTestFailed()) return;
        QCOMPARE(m_navit->set_layout_by_name("Car"), 0);
        QVERIFY(m_navit->setVehicle("Evening"));
        QTRY_COMPARE(layout(), "Car-dark");
        QVERIFY(m_navit->setVehicle("Moving"));
        QTRY_COMPARE(layout(), "Car");
    }

    void passengerGoesOn() {
        typeTown("Al");
        drive();
        if (QTest::currentTestFailed()) return;
        clickButton("I'm a passenger");
        QTRY_VERIFY(!m_state->isReduced());
        waitForTheGuard();
        QTRY_VERIFY(textField()->hasActiveFocus());
        typeText("p");
        QCOMPARE(addresses()->getSearchQuery(), "Alp");
        QTest::qWait(1000); /* the vehicle still drives */
        QVERIFY(!m_state->isReduced());
        /* the next drive begins without a passenger */
        park();
        drive();
    }

    /** Some products don't allow it */
    void passengerCanBeForbidden() {
        const auto finished = qScopeGuard([this] { m_state->setRestrictions(m_restrictions); });
        m_state->setRestrictions({.passenger_override = false});
        openSearch();
        drive();
        if (QTest::currentTestFailed()) return;
        QVERIFY(findText("Addresses and more when parked"));
        QVERIFY(!m_gui.findButton("I'm a passenger"));
        m_layout->setState("");
        openMenu();
        QVERIFY(findText("More when parked"));
        QVERIFY(!m_gui.findButton("I'm a passenger"));
        m_state->allowPassenger();
        QTest::qWait(300);
        QVERIFY(m_state->isReduced());
    }

    void canBeSwitchedOff() {
        const auto finished = qScopeGuard([this] { m_state->setRestrictions(m_restrictions); });
        m_state->setRestrictions({.enabled = false});
        QVERIFY(m_navit->setVehicle("Moving"));
        QTRY_VERIFY(m_navit->getVehicleState().speed > 50);
        QTest::qWait(1000);
        QVERIFY(!m_state->isReduced());
    }

    /** A finger that was on its way when something has changed */
    void ignoresTouchesRightAfterAChange() {
        openSearch();
        QVERIFY(m_navit->setVehicle("Moving"));
        QTRY_VERIFY(m_state->isReduced());
        /* the button is where the text was */
        m_gui.click(m_gui.findButton("I'm a passenger"));
        QTest::qWait(300);
        QVERIFY(m_state->isReduced());
        QCOMPARE(m_layout->state(), "searchDrawerOpen");
        waitForTheGuard();
        m_gui.click(m_gui.findButton("I'm a passenger"));
        QTRY_VERIFY(!m_state->isReduced());
    }

    /** A finger is on an entry when the vehicle starts, and there is another one below it when it is lifted */
    void usesWhatWasTouchedBeforeAChange() {
        QSignalSpy added(m_layout->findChild<RouteController *>(), SIGNAL(destinationAdded(QString, QPoint)));
        openSearch();
        const QStringList first = completeRows(m_search);
        wheel(findText(first.value(0)));
        /* First it goes beyond the last row, where nothing can be seen. How long that takes depends on the pictures. */
        const auto is_scrolling = [this] {
            return std::ranges::any_of(GuiFixture::findItems(m_search, "GlanceList"), [](const QQuickItem *list) {
                return list->isVisible() && list->property("moving").toBool();
            });
        };
        QTRY_VERIFY(!is_scrolling());
        const QString touched = completeRows(m_search).value(1);
        QVERIFY2(!touched.isEmpty() && !first.contains(touched), qPrintable(rows(m_search).join(", ")));
        const QPoint finger = rect(findText(touched)).center().toPoint();
        m_gui.window->grabWindow();
        QTest::mousePress(m_gui.window, Qt::LeftButton, {}, finger);
        QVERIFY(m_navit->setVehicle("Moving"));
        QTRY_VERIFY(m_state->isReduced());
        QCOMPARE(rows(m_search).value(0), first.value(0));
        QTest::mouseRelease(m_gui.window, Qt::LeftButton, {}, finger);
        QTRY_COMPARE(added.size(), 1);
        QCOMPARE(added[0][0].toString(), touched);
        cancelRoute();
    }

    /** Touch the buttons on the map while the vehicle moves */
    void mapCanBeUsed() {
        drive();
        if (QTest::currentTestFailed()) return;
        auto *map = m_layout->property("navit1").value<QQuickItem *>();
        QVERIFY(map);
        map->setProperty("followVehicle", true);
        const QPoint middle = rect(m_layout).center().toPoint();
        QTest::mouseClick(m_gui.window, Qt::LeftButton, {}, middle);
        QCOMPARE(m_layout->state(), "mapControlsVisible");
        /* it can be as close as possible already */
        const auto scale = [this] { return m_gui.view().scale(); };
        const long before = scale();
        clickButton("md-remove.svg");
        QTRY_VERIFY2(scale() > before, qPrintable(QString("%1, %2").arg(before).arg(scale())));
        clickButton("md-add.svg");
        QTRY_COMPARE(scale(), before);

        QTest::mousePress(m_gui.window, Qt::LeftButton, {}, middle);
        for (int i = 1; i <= 10; i++) QTest::mouseMove(m_gui.window, middle + QPoint(-10 * i, 5 * i));
        QTest::mouseRelease(m_gui.window, Qt::LeftButton, {}, middle + QPoint(-100, 50));
        QTRY_VERIFY(!map->property("followVehicle").toBool());
        clickButton("md-locate.svg");
        QTRY_VERIFY(map->property("followVehicle").toBool() && !map->property("away").toBool());
    }

    void hasNoWarnings() { QVERIFY2(m_gui.warnings.isEmpty(), qPrintable(m_gui.warnings.join('\n'))); }

    void cleanupTestCase() { m_gui.stop(); }
};

int main(int argc, char **argv) {
    GuiFixture::prepareEnvironment();
    QGuiApplication app(argc, argv);
    GuiFixture::prepareApplication(app);
    TestDriving test;
    return run_test_part(test);
}

#include "testDriving.moc"
