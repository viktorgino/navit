/**
 * @file
 * @brief Which trip is there again after the program was closed, or after the power was turned off
 *
 * That is only one that the driver has started, and not the destination whose route he only looks at. A second process
 * is the program that crashes, and the one that is started afterwards.
 */

#include <QProcess>
#include <cstdlib>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

#include "core/bookmarks_store.h"
#include "core/core_thread.h"
#include "core/given_way.h"
#include "core/router.h"
#include "graphics/gui/navigationstate.h"
#include "graphics/gui/routecontroller.h"
#include "gui_fixture.h"

/** The whole program with a parked vehicle, and what a driver does with it */
class Car {
   public:
    GuiFixture gui;

    /**
     * @param folder For the data of the user, the one of the program if it is empty
     * @param has_position Otherwise there is only one after the vehicle "Parked" was chosen
     */
    void start(const QString &folder = {}, bool has_position = true) {
        PositionRecord record;
        record.fix = {
            .coord = {48.0912, 11.501}, .speed = 0, .direction = 0, .valid = true, .timestampSecs = 1718966400};
        gui.writeTrack("parked.nmea", {record});
        record.fix.valid = false;
        gui.writeTrack("garage.nmea", {record});
        gui.start([&](QJsonObject &config) {
            QJsonArray vehicles;
            for (const char *name : {"Parked", "Garage"}) {
                vehicles.append(QJsonObject{
                    {"name", name},
                    {"enabled", true},
                    {"active", vehicles.isEmpty() == has_position ? 1 : 0},
                    {"profilename", "car"},
                    {"source", "file:" + gui.dir.filePath(QString(name).toLower() + ".nmea")},
                    {"interval", 1000}});
            }
            record.fix.valid = true;
            record.fix.speed = 70;
            record.fix.direction = 90;
            std::vector<PositionRecord> track;
            for (int i = 0; i < 400; i++) {
                record.fix.coord = {51.5, 2.001 + 0.0002 * i};
                record.fix.timestampSecs++;
                track.push_back(record);
            }
            gui.writeTrack("moving.nmea", track);
            vehicles.append(QJsonObject{
                {"name", "Moving"},
                {"enabled", true},
                {"profilename", "car"},
                {"source", "file:" + gui.dir.filePath("moving.nmea")},
                {"interval", 50}});
            config["vehicle"] = vehicles;
            gui.addRoads(config);
            if (!folder.isEmpty()) qputenv("NAVIT_USER_DATADIR", folder.toLocal8Bit());
        });
    }
    RouteController &route() const { return *gui.layout->findChild<RouteController *>(); }
    QStringList destinations() const {
        CoreThread::run([] {}, true);
        QCoreApplication::processEvents();
        return route().destinations();
    }
    bool hasRoute() const {
        return gui.layout->findChild<NavigationState *>()->status() == NavigationState::Navigating;
    }
    /** In meters, 0 if there is no route to this destination yet */
    int routeLength(const QString &destination) const {
        int ret = 0;
        CoreThread::run(
            [&] {
                const RouteState state = gui.navit->get_route()->state();
                const std::vector<RouteWaypoint> &waypoints = state.route->waypoints;
                if (state.status == RouteStatus::Done && waypoints.back().description == destination)
                    ret = state.route->totalDistance;
            },
            true);
        return ret;
    }
    void openCard(const QString &name, double lat, double lng = 11.501) const {
        const struct pcoord c = GuiFixture::place(lat, lng);
        QVERIFY(QMetaObject::invokeMethod(gui.layout, "openPlace", QVariant(QPoint(c.x, c.y)), QVariant(name)));
        QTRY_VERIFY(gui.findItem("PlaceSheet")->isVisible());
    }
    void click(const char *button) const {
        gui.clickSettled([&] { return gui.findButton(button); }, button);
    }
    /** Open the page with the route to a place, which isn't started yet */
    void choose(const QString &name, double lat, double lng = 11.501) const {
        openCard(name, lat, lng);
        click("Navigate");
        QTRY_COMPARE(destinations(), QStringList{name});
        QTRY_COMPARE(gui.layout->state(), "routeOverview");
        QTRY_COMPARE(gui.findItem("RoutePreview")->opacity(), 1);
        QVERIFY(!route().isStarted());
    }
    void addStop(const QString &name, double lat) const {
        const qsizetype count = destinations().size();
        openCard(name, lat);
        gui.addStop([this](const char *button) { click(button); });
        QTRY_COMPARE(destinations().size(), count + 1);
        QTRY_COMPARE(gui.layout->state(), "routeOverview");
        QTRY_COMPARE(gui.findItem("RoutePreview")->opacity(), 1);
    }
    /** A trip to the zoo, with a stop at the market */
    void beginTrip() const {
        choose("Zoo", 48.102);
        click("Start");
        QTRY_COMPARE(gui.layout->state(), "");
        addStop("Market", 48.098);
        click("Close");
        QTRY_COMPARE(gui.layout->state(), "");
    }
};

class TestTripRestart : public QObject {
    Q_OBJECT

    Car m_car;
    const QStringList m_trip{"Market", "Zoo"};

    /** The trip that the next start would find now */
    static QStringList saved() {
        CoreThread::run([] {}, true);
        QStringList ret;
        if (const auto trip = BookmarksStore(BookmarksStore::defaultFile()).destination()) {
            for (const SavedPlace &place : trip->waypoints) ret << place.label;
        }
        return ret;
    }
    QString bar() const { return m_car.gui.findItem("MapNavigationBar")->state(); }

    /** Run this program again @return What went wrong, empty if nothing */
    static QString runAgain(const QStringList &arguments, int expected_code) {
        QProcess program;
        program.setProcessChannelMode(QProcess::ForwardedChannels);
        program.start(QCoreApplication::applicationFilePath(), arguments);
        if (!program.waitForFinished(60000)) {
            program.kill();
            program.waitForFinished();
            return "it hangs";
        }
        if (program.exitStatus() != QProcess::NormalExit || program.exitCode() != expected_code)
            return QString("exit code %1").arg(program.exitCode());
        return {};
    }

   private slots:
    void initTestCase() { m_car.start(); }

    void init() {
        QVERIFY(m_car.gui.setVehicle("Parked"));
        m_car.gui.navit->set_destination(nullptr, nullptr, 0);
        QTRY_COMPARE(m_car.destinations(), QStringList());
        QTRY_COMPARE(m_car.gui.layout->state(), "");
        QCOMPARE(saved(), QStringList());
    }

    void onlyLookedAt() {
        m_car.choose("Zoo", 48.102);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(saved(), QStringList());
        /* a stop doesn't start it */
        m_car.addStop("Market", 48.098);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(saved(), QStringList());
        QVERIFY(!m_car.route().isStarted());
        m_car.click("Cancel");
        QTRY_COMPARE(m_car.destinations(), QStringList());
        QCOMPARE(saved(), QStringList());
        QCOMPARE(bar(), "");
    }

    void started() {
        m_car.choose("Zoo", 48.102);
        if (QTest::currentTestFailed()) return;
        m_car.click("Start");
        QTRY_COMPARE(saved(), QStringList{"Zoo"});
        /* now each change belongs to the trip */
        m_car.addStop("Market", 48.098);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(saved(), m_trip);
        QVERIFY(m_car.gui.findButton("Close"));
        CoreThread::run([this] { m_car.gui.navit->remove_waypoint(); }, true);
        QCOMPARE(saved(), QStringList{"Zoo"});
        m_car.click("Close");
        m_car.route().cancelNavigation();
        QTRY_COMPARE(m_car.destinations(), QStringList());
        QCOMPARE(saved(), QStringList());
    }

    /** The driver looks at the route to another place during a trip, and doesn't want to go there */
    void anotherPlaceDuringATrip() {
        m_car.beginTrip();
        if (QTest::currentTestFailed()) return;
        QCOMPARE(saved(), m_trip);
        for (const char *name : {"Harbour", "Castle"}) {
            m_car.choose(name, 48.100);
            if (QTest::currentTestFailed()) return;
            QCOMPARE(saved(), m_trip);
        }
        /* not the harbour, nobody has started to go there */
        m_car.click("Cancel");
        QTRY_COMPARE(m_car.destinations(), m_trip);
        QCOMPARE(m_car.gui.layout->state(), "");
        QVERIFY(m_car.route().isStarted());
        QTRY_COMPARE(bar(), "navigationState");
        QCOMPARE(saved(), m_trip);
        /* nothing comes after it */
        QTest::qWait(300);
        QCOMPARE(m_car.gui.layout->state(), "");
        QCOMPARE(m_car.destinations(), m_trip);
    }

    void anotherTrip() {
        m_car.beginTrip();
        m_car.choose("Harbour", 48.100);
        if (QTest::currentTestFailed()) return;
        m_car.click("Start");
        QTRY_COMPARE(saved(), QStringList{"Harbour"});
        m_car.choose("Castle", 48.099);
        if (QTest::currentTestFailed()) return;
        m_car.click("Cancel");
        QTRY_COMPARE(m_car.destinations(), QStringList{"Harbour"});
        QCOMPARE(saved(), QStringList{"Harbour"});
    }

    /** The place is where the vehicle is, so it is reached while the driver looks at the route */
    void reachedWithoutAStart() {
        m_car.beginTrip();
        if (QTest::currentTestFailed()) return;
        m_car.gui.navit->setDestinations({});
        struct pcoord here = GuiFixture::place(48.0912, 11.501);
        m_car.gui.navit->set_destination(&here, "Here", 1);
        QTRY_COMPARE(m_car.gui.layout->state(), "routeOverview");
        CoreThread::run([&] { m_car.gui.navit->restoreTrip(); }, true); /* like in updateVehiclePosition() */
        QTRY_COMPARE(m_car.destinations(), m_trip);
        QVERIFY(m_car.route().isStarted());
        QCOMPARE(saved(), m_trip);
        m_car.click("Close");
        QCOMPARE(m_car.destinations(), m_trip);
    }

    /** One of the three roads that isn't the usual one. It isn't lost if he looks at another place. */
    void anotherWay() {
        const auto choose_other = [&] {
            uint64_t number = 0;
            CoreThread::run(
                [&] {
                    const Router &router = *m_car.gui.navit->get_route();
                    const uint64_t current = router.result()->number;
                    for (const auto &route : router.routes()) {
                        if (route->number != current) number = route->number;
                    }
                },
                true);
            if (number) m_car.gui.navit->chooseRoute(number);
            return number != 0;
        };
        QVERIFY(m_car.gui.setVehicle("Village"));
        QTRY_VERIFY(m_car.gui.navit->getVehicleState().valid && m_car.gui.navit->getVehicleState().position.lng < 3);
        m_car.choose("East", 51.5, 2.109);
        if (QTest::currentTestFailed()) return;
        QTRY_VERIFY(m_car.routeLength("East") > 0);
        const int usual = m_car.routeLength("East");
        QTRY_VERIFY(choose_other());
        QTRY_VERIFY(m_car.routeLength("East") != usual);
        const int chosen = m_car.routeLength("East");
        m_car.click("Start");
        QTRY_COMPARE(m_car.gui.layout->state(), "");
        for (int i = 0; i < 2; i++) {
            /* with and without a route to it, and the second time perhaps before the way was found again */
            m_car.choose("Shop", 51.5, 2.05);
            if (QTest::currentTestFailed()) return;
            if (i == 0) QTRY_VERIFY(m_car.routeLength("Shop") > 0);
            m_car.click("Cancel");
            QTRY_COMPARE(m_car.destinations(), QStringList{"East"});
            QVERIFY(m_car.route().isStarted());
            if (i == 0) QTRY_COMPARE(m_car.gui.layout->state(), "");
        }
        QTRY_COMPARE(m_car.routeLength("East"), chosen);
        /* he can go back to the usual one, and nothing changes that */
        CoreThread::run(
            [&] {
                Router &router = *m_car.gui.navit->get_route();
                for (const auto &route : router.routes()) {
                    if (route->isUsual) m_car.gui.navit->chooseRoute(route->number);
                }
            },
            true);
        QTest::qWait(200);
        QCOMPARE(m_car.routeLength("East"), usual);
    }

    /** The vehicle doesn't wait while the driver looks at another place */
    void passedAStop() {
        const auto waypoint = [](const char *name, double lng) {
            const struct pcoord c = GuiFixture::place(51.5, lng);
            return RouteWaypoint{{c.x, c.y}, c.pro, name};
        };
        QVERIFY(m_car.gui.setVehicle("Moving"));
        QTRY_VERIFY(m_car.gui.navit->getVehicleState().valid);
        QTRY_VERIFY(std::abs(m_car.gui.navit->getVehicleState().position.lng - 2.004) < 0.003);
        m_car.gui.navit->setDestinations({waypoint("Stop", 2.03), waypoint("Bend", 2.05), waypoint("East", 2.109)});
        m_car.gui.navit->startTrip();
        QTRY_VERIFY(m_car.routeLength("East") > 0);
        QCOMPARE(saved(), (QStringList{"Stop", "Bend", "East"}));
        const struct pcoord shop = GuiFixture::place(51.5, 2.1);
        m_car.route().setDestination("Shop", {shop.x, shop.y});
        QTRY_COMPARE(m_car.destinations(), QStringList{"Shop"});
        QCOMPARE(saved(), (QStringList{"Stop", "Bend", "East"}));
        /* also in the file, so it isn't there again after a crash either */
        QTRY_COMPARE_WITH_TIMEOUT(saved(), (QStringList{"Bend", "East"}), 20000);
        const double lng = m_car.gui.navit->getVehicleState().position.lng;
        QVERIFY2(std::abs(lng - 2.03) < 0.002, qPrintable(QString::number(lng)));
        m_car.route().restoreTrip();
        QTRY_COMPARE(m_car.destinations(), (QStringList{"Bend", "East"}));
        QVERIFY(m_car.route().isStarted());

        /* the trip is over if its last destination was reached */
        m_car.gui.navit->setDestinations({waypoint("Near", 2.055)});
        QTRY_COMPARE(saved(), QStringList{"Near"});
        m_car.route().setDestination("Shop", {shop.x, shop.y});
        QTRY_COMPARE_WITH_TIMEOUT(saved(), QStringList(), 20000);
        QCOMPARE(m_car.destinations(), QStringList{"Shop"});
        m_car.route().restoreTrip();
        QTRY_COMPARE(m_car.destinations(), QStringList());
        QVERIFY(!m_car.route().isStarted());
    }

    /** A place that was touched on the map by mistake isn't a recent one */
    void recentPlaces() {
        const auto recents = [&] {
            CoreThread::run([] {}, true);
            QStringList ret;
            for (const SavedPlace &place : m_car.gui.navit->getBookmarks().recents()) ret << place.label;
            return ret;
        };
        const struct pcoord c = GuiFixture::place(48.103, 11.503);
        const QStringList before = recents();
        m_car.route().lookAtDestination("Kiosk", {c.x, c.y});
        QTRY_COMPARE(m_car.destinations(), QStringList{"Kiosk"});
        QTRY_COMPARE(m_car.gui.layout->state(), "routeOverview");
        QCOMPARE(recents(), before);
        m_car.route().restoreTrip();
        QTRY_COMPARE(m_car.destinations(), QStringList());
        m_car.route().lookAtDestination("Kiosk", {c.x, c.y});
        QTRY_COMPARE(m_car.destinations(), QStringList{"Kiosk"});
        m_car.route().startTrip();
        QTRY_COMPARE(recents().value(0), "Kiosk");
        QCOMPARE(recents().count("Kiosk"), 1);
    }

    void afterACrash_data() {
        QTest::addColumn<QStringList>("steps");
        QTest::addColumn<QString>("expected");
        QTest::newRow("page of a route") << QStringList{"look"} << "";
        QTest::newRow("page of a route during a trip") << QStringList{"trip", "look"} << "Market|Zoo started";
        QTest::newRow("a way that is followed as it is")
            << QStringList{"given"} << "Harbour started way 1200 after 500";
        QTest::newRow("without buildings") << QStringList{"flat"} << " flat";
        QTest::newRow("without the voice") << QStringList{"trip", "mute"} << "Market|Zoo started muted";
    }
    void afterACrash() {
        QFETCH(QStringList, steps);
        QFETCH(QString, expected);
        QTemporaryDir folder;
        QVERIFY(folder.isValid());
        QCOMPARE(runAgain(QStringList{"--crash", folder.path()} + steps, 3), "");
        QCOMPARE(runAgain({"--start", folder.path()}, 0), "");
        QFile found(folder.filePath("trip.txt"));
        QVERIFY(found.open(QIODevice::ReadOnly));
        QCOMPARE(QString::fromUtf8(found.readAll()), expected);
    }

    /** "Start" is useful without GPS: the trip begins as soon as there is a position, and until then it says so */
    void withoutAPosition() {
        QTemporaryDir folder;
        QVERIFY(folder.isValid());
        QCOMPARE(runAgain({"--garage", folder.path()}, 0), "");
    }

    void hasNoWarnings() { QVERIFY2(m_car.gui.warnings.isEmpty(), qPrintable(m_car.gui.warnings.join('\n'))); }
    void cleanupTestCase() { m_car.gui.stop(); }
};

/** The second process: it does something and is gone, or writes down which trip is there after its start */
class SecondProcess : public QObject {
    Q_OBJECT

    const QStringList m_arguments;

   public:
    explicit SecondProcess(const QStringList &arguments) : m_arguments(arguments) {}

    static void beginWithoutPosition(const Car &car) {
        QVERIFY(!car.gui.navit->getVehicleState().valid);
        car.choose("Harbour", 48.100);
        if (QTest::currentTestFailed()) return;
        const auto *preview = car.gui.findItem("RoutePreview");
        const QString text = "Waiting for the position of the vehicle";
        QTRY_COMPARE(preview->property("message").toString(), text);
        const auto *waiting = car.gui.layout->findChild<QQuickItem *>("routeCalculating");
        QVERIFY(waiting && !waiting->isVisible());
        car.click("Start");
        QTRY_VERIFY(waiting->isVisible());
        QVERIFY(waiting->property("waiting").toBool());
        QVERIFY(car.gui.setVehicle("Parked"));
        QTRY_VERIFY(!waiting->isVisible());
        QCOMPARE(car.destinations(), QStringList{"Harbour"});
        QTRY_VERIFY(car.hasRoute());
        QCOMPARE(car.gui.layout->state(), "");
    }

   private slots:
    void run() {
        Car car;
        car.start(m_arguments[2], m_arguments[1] != "--garage");
        if (QTest::currentTestFailed()) return;
        if (m_arguments[1] == "--garage") {
            beginWithoutPosition(car);
            car.gui.stop();
            return;
        }
        if (m_arguments[1] == "--start") {
            QTest::qWait(500);
            const QString trip = car.destinations().join('|');
            QFile found(m_arguments[2] + "/trip.txt");
            QVERIFY(found.open(QIODevice::WriteOnly));
            found.write((trip.isEmpty() ? trip : trip + (car.route().isStarted() ? " started" : "")).toUtf8());
            for (const RouteWaypoint &stop : car.gui.navit->get_route()->destinations()) {
                if (!stop.way) continue;
                found.write(" way " + QByteArray::number(qRound(stop.way->length() / 50) * 50));
                found.write(" after " + QByteArray::number(qRound(stop.way->done() / 50) * 50));
            }
            if (car.gui.navit->get_speech()->isMuted()) found.write(" muted");
            if (!car.gui.navit->isShowingBuildings()) found.write(" flat");
            car.gui.stop();
            return;
        }
        if (m_arguments.contains("given")) {
            const std::shared_ptr<const GivenWay> way = GivenWay::of({{{48.0912, 11.501}, {48.102, 11.501}}});
            QVERIFY(way);
            way->setDone(500);
            const struct pcoord end = GuiFixture::place(48.102, 11.501);
            car.gui.navit->lookAtRoute(
                {RouteWaypoint{.point = {end.x, end.y}, .pro = end.pro, .description = "Harbour", .way = way}});
            car.gui.navit->startTrip();
            CoreThread::run([] {}, true);
            std::_Exit(3);
        }
        if (m_arguments.contains("trip")) car.beginTrip();
        if (m_arguments.contains("flat")) {
            car.gui.navit->setShowBuildings(false);
            QTRY_VERIFY(!BookmarksStore(BookmarksStore::defaultFile()).isShowingBuildings());
        }
        if (m_arguments.contains("mute")) {
            car.click("md-volume-high.svg");
            QTRY_VERIFY(BookmarksStore(BookmarksStore::defaultFile()).isVoiceMuted());
        }
        car.choose("Harbour", 48.100);
        if (QTest::currentTestFailed()) return;
        CoreThread::run([] {}, true);
#ifdef Q_OS_WIN
        /* the libraries would still clean up otherwise, and Qt can wait there for a thread that is gone */
        TerminateProcess(GetCurrentProcess(), 3);
#endif
        std::_Exit(3);
    }
};

int main(int argc, char **argv) {
    GuiFixture::prepareEnvironment();
    QGuiApplication app(argc, argv);
    GuiFixture::prepareApplication(app);
    const QStringList arguments = app.arguments();
    if (QStringList{"--crash", "--start", "--garage"}.contains(arguments.value(1))) {
        SecondProcess process(arguments);
        return QTest::qExec(&process, QStringList{arguments[0], "-silent"});
    }
    TestTripRestart test;
    return QTest::qExec(&test, argc, argv);
}

#include "testTripRestart.moc"
