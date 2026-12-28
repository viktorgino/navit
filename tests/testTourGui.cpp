/**
 * @file
 * @brief Files with places, routes and tracks in the whole program: opening, following, and writing them
 */

#include <QSignalSpy>
#include <algorithm>

#include "core/core_thread.h"
#include "core/geometry.h"
#include "core/given_way.h"
#include "core/open_requests.h"
#include "core/router.h"
#include "core/tour_file.h"
#include "graphics/gui/navigationstate.h"
#include "graphics/gui/routecontroller.h"
#include "graphics/gui/tourcontroller.h"
#include "gui_fixture.h"

class TestTourGui : public QObject {
    Q_OBJECT

    GuiFixture m_gui;
    Navit *m_navit = nullptr;
    QQuickItem *m_layout = nullptr, *m_sheet = nullptr;
    TourController *m_tours = nullptr;
    QTemporaryDir m_stick;

    /** Along the Forest Road, which isn't the fastest way */
    static QByteArray track(const QByteArray &name = "Forest Tour") {
        return "<gpx version='1.1' creator='test' xmlns='http://www.topografix.com/GPX/1/1'>"
               "<wpt lat='51.49' lon='2.05'><name>Old Oak</name></wpt>"
               "<wpt lat='51.5' lon='2.1'><name>Inn &amp; Garden</name></wpt>"
               "<trk><name>" +
               name +
               "</name><trkseg><trkpt lat='51.5' lon='1.995'/><trkpt lat='51.5' lon='2.0'/>"
               "<trkpt lat='51.486' lon='2.05'/><trkpt lat='51.5' lon='2.1'/><trkpt lat='51.5' lon='2.105'/>"
               "</trkseg></trk></gpx>";
    }
    void writeFile(const QString &name, const QByteArray &data) const {
        QFile file(m_stick.filePath(name));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(data), data.size());
    }

    /** Like the command line does it */
    void open(const QString &name) const {
        QVERIFY(m_navit->getOpenRequests().add(m_stick.filePath(name)));
        QTRY_COMPARE(m_layout->state(), "tourOpen");
        QTRY_VERIFY(m_tours->page() == TourController::Content || m_tours->page() == TourController::Nothing);
    }
    void clickButton(const char *name) const {
        m_gui.clickSettled([&] { return m_gui.findButton(name); }, name);
    }
    QQuickItem *findText(const QString &text) const {
        for (QQuickItem *item : GuiFixture::findItems(m_layout, "QQuickText")) {
            if (item->isVisible() && item->property("text").toString() == text) return item;
        }
        return nullptr;
    }
    void clickText(const char *text) const {
        m_gui.clickSettled([&] { return findText(text); }, text);
    }

    RouteState route() const {
        RouteState ret;
        CoreThread::run([&] { ret = m_navit->get_route()->state(); }, true);
        return ret;
    }
    std::vector<RouteWaypoint> destinations() const {
        std::vector<RouteWaypoint> ret;
        CoreThread::run([&] { ret = m_navit->get_route()->destinations(); }, true);
        return ret;
    }
    bool isStarted() const {
        bool ret = false;
        CoreThread::run([&] { ret = m_navit->isTripStarted(); }, true);
        return ret;
    }
    /** The overview of a track opens before the screen knows the destination, nobody touches the button so early */
    void startTrip() const {
        const auto *controller = m_layout->findChild<RouteController *>();
        QVERIFY(controller);
        QTRY_VERIFY(!controller->destinations().isEmpty());
        QVERIFY(QMetaObject::invokeMethod(m_gui.findItem("RoutePreview"), "started"));
    }
    /** What the map shows of the file */
    int shownLines() const {
        int ret = 0;
        CoreThread::run(
            [&] {
                const auto lines = m_navit->getShownLines();
                ret = lines ? static_cast<int>(lines->segments.size()) : 0;
            },
            true);
        return ret;
    }

    /** Everything can be read and touched */
    void checkLayout(const QSize &size) const {
        m_gui.window->resize(size);
        QTRY_COMPARE(m_layout->size().toSize(), size);
        m_gui.window->grabWindow();
        const QRectF sheet = GuiFixture::rect(m_sheet), all({}, size);
        QVERIFY(all.contains(sheet));
        QVERIFY(sheet.width() * sheet.height() < all.width() * all.height() * 0.65); /* the map is beside it */
        for (const QQuickItem *button : GuiFixture::findItems(m_sheet, "ThemeButton")) {
            if (button->isVisible()) QVERIFY(sheet.contains(GuiFixture::rect(button)));
        }
        const auto *list = m_sheet->findChild<QQuickItem *>("tourList");
        QVERIFY(list && list->height() >= m_gui.findItem("PageHeader")->height() * 0.9);
        QVERIFY(sheet.contains(GuiFixture::rect(list)));
    }

   private slots:
    void initTestCase() {
        m_gui.start([this](QJsonObject &config) {
            m_gui.addRoads(config);
            QJsonArray vehicles = config["vehicle"].toArray();
            QJsonObject vehicle = vehicles.last().toObject();
            vehicle["log"] = QJsonObject{
                {"enabled", true},
                {"type", "gpx"},
                {"data", m_gui.dir.filePath("drive.gpx")},
                {"flush_size", 1000000},
                {"flush_time", 1000}};
            vehicles.replace(vehicles.size() - 1, vehicle);
            std::vector<PositionRecord> records;
            for (int i = 0; i < 2000; i++) {
                PositionRecord record;
                record.fix = {
                    .coord = {51.5, (i < 2 ? 1.981 : 1.991) + i % 2 * 0.0001},
                    .speed = 0,
                    .direction = 90,
                    .valid = true,
                    .timestampSecs = 1718966400 + qint64(records.size())};
                records.push_back(record);
            }
            /* it moves a little, so there is a drive, and once it is somewhere else at once */
            m_gui.writeTrack("village.nmea", records);
            records.clear();
            for (int i = 0; i < 2000; i++) {
                PositionRecord record;
                record.fix = {
                    .coord = {51.5, 1.991 + i * 0.00002},
                    .speed = 50,
                    .direction = 90,
                    .valid = true,
                    .timestampSecs = 1718966400 + i};
                records.push_back(record);
            }
            m_gui.writeTrack("moving.nmea", records);
            vehicles.append(QJsonObject{
                {"name", "Moving"},
                {"enabled", true},
                {"profilename", "car"},
                {"source", "file:" + m_gui.dir.filePath("moving.nmea")},
                {"interval", 50},
                {"follow", 1}});
            /* away from all roads */
            records.resize(1);
            records[0].fix.coord = {51.52, 1.991};
            records[0].fix.speed = 0;
            m_gui.writeTrack("field.nmea", records);
            vehicles.append(QJsonObject{
                {"name", "Field"},
                {"enabled", true},
                {"profilename", "car"},
                {"source", "file:" + m_gui.dir.filePath("field.nmea")},
                {"interval", 1000},
                {"follow", 1}});
            config["vehicle"] = vehicles;
            config["driving_restrictions"] = QJsonObject{{"enabled", true}};
        });
        if (QTest::currentTestFailed()) return;
        QVERIFY(m_stick.isValid());
        qputenv("NAVIT_DRIVES", m_stick.path().toLocal8Bit());
        m_navit = m_gui.navit.get();
        m_layout = m_gui.layout;
        m_sheet = m_gui.findItem("TourSheet");
        m_tours = m_layout->findChild<TourController *>();
        QVERIFY(m_sheet && m_tours);
        QVERIFY(m_gui.setVehicle("Village"));
        /* it starts in another place, the lengths below are from where it is then */
        QTRY_VERIFY(m_navit->getVehicleState().valid && m_navit->getVehicleState().position.lng > 1.989);
        writeFile("forest.gpx", track());
        writeFile("damaged.gpx", track().chopped(40));
        writeFile("notes.gpx", "Nothing at all");
        writeFile(
            "plan.gpx",
            "<gpx version='1.1' xmlns='http://www.topografix.com/GPX/1/1'><rte><name>Two Stops</name>"
            "<rtept lat='51.5' lon='1.991'/><rtept lat='51.4902' lon='2.035'><name>Oak</name></rtept>"
            "<rtept lat='51.5' lon='2.105'><name>East Village</name></rtept></rte></gpx>");
    }

    void init() {
        m_gui.window->resize(1280, 720);
        m_tours->close();
        m_layout->setState("");
        CoreThread::run([this] { m_navit->set_destination(nullptr, nullptr, 0); }, true);
        QTRY_COMPARE(m_gui.destinationCount(), 0);
        QTRY_COMPARE(m_layout->state(), "");
    }

    void choosesAFile() {
        m_layout->setState("menuDrawerOpen");
        clickText("Routes and Tracks");
        QTRY_COMPARE(m_layout->state(), "tourOpen");
        QTRY_COMPARE(m_tours->files().size(), 4);
        for (const QSize size : {QSize(480, 800), QSize(1280, 720), QSize(800, 480)}) {
            checkLayout(size);
            if (QTest::currentTestFailed()) return;
        }
        QVERIFY(QMetaObject::invokeMethod(m_sheet->findChild<QQuickItem *>("tourList"), "positionViewAtEnd"));
        clickText("forest.gpx");
        QTRY_COMPARE(m_tours->page(), TourController::Content);
        QCOMPARE(m_tours->entries().size(), 2);
        QCOMPARE(m_tours->problem(), "");
        QCOMPARE(m_tours->current(), 0);
        QTRY_COMPARE(shownLines(), 1);
        QTRY_VERIFY(findText("Forest Tour"));
        for (const QSize size : {QSize(480, 800), QSize(1280, 720), QSize(800, 480)}) {
            checkLayout(size);
            if (QTest::currentTestFailed()) return;
            QVERIFY(m_gui.findButton("Follow as it is"));
            QVERIFY(m_gui.findButton("Calculate a route"));
        }
        /* nothing has changed */
        QCOMPARE(m_gui.destinationCount(), 0);
        QVERIFY(m_navit->getBookmarks().favourites().isEmpty());

        /* back to the list, and then to the map */
        clickButton("md-arrow-back.svg");
        QTRY_COMPARE(m_tours->page(), TourController::Files);
        QTRY_COMPARE(shownLines(), 0);
        QTRY_COMPARE(m_tours->files().size(), 4);
        clickButton("md-close.svg");
        QTRY_COMPARE(m_layout->state(), "");
        QCOMPARE(m_tours->page(), TourController::Closed);
    }

    void followsTheTrack() {
        open("forest.gpx");
        clickButton("Follow as it is");
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        QTRY_COMPARE(route().status, RouteStatus::Done);
        /* the driver only looks at it */
        QVERIFY(!isStarted());
        QCOMPARE(shownLines(), 0);
        const std::vector<RouteWaypoint> stops = destinations();
        QCOMPARE(stops.size(), 1);
        QVERIFY(stops[0].way);
        QCOMPARE(stops[0].description, "Forest Tour");
        QCOMPARE_LT(std::abs(route().route->totalDistance - (stops[0].way->length() + 280)), 60);
        QCOMPARE_GT(route().route->totalDistance, 8200);
        startTrip();
        if (QTest::currentTestFailed()) return;
        QTRY_VERIFY(isStarted());
        /* it is there again after the next start */
        const auto saved = m_navit->getBookmarks().destination();
        QVERIFY(saved);
        QCOMPARE(saved->ways.size(), 1);
        QCOMPARE(saved->ways[0].line.size(), static_cast<qsizetype>(stops[0].way->line().size()));
    }

    /** The driver has to know that nobody tells him where to turn */
    void tellsWhereNoRoadIs() {
        writeFile(
            "field.gpx",
            "<gpx><trk><trkseg><trkpt lat='51.52' lon='1.991'/><trkpt lat='51.53' lon='1.991'/>"
            "<trkpt lat='51.53' lon='1.995'/></trkseg></trk></gpx>");
        QVERIFY(m_gui.setVehicle("Field"));
        QTRY_VERIFY(m_navit->getVehicleState().position.lat > 51.515);
        open("field.gpx");
        QFile::remove(m_stick.filePath("field.gpx"));
        clickButton("Follow as it is");
        QTRY_COMPARE(route().status, RouteStatus::Done);
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        startTrip();
        if (QTest::currentTestFailed()) return;
        QTRY_VERIFY(findText("There is no road here. Follow the line."));
        for (const QSize size : {QSize(480, 800), QSize(1280, 720), QSize(800, 480)}) {
            m_gui.window->resize(size);
            QTRY_COMPARE(m_layout->size().toSize(), size);
            QVERIFY(QRectF({}, size).contains(GuiFixture::rect(m_layout->findChild<QQuickItem *>("noRoute"))));
        }
        QVERIFY(m_gui.setVehicle("Village"));
        QTRY_VERIFY(m_navit->getVehicleState().position.lat < 51.505);
    }

    void tellsWhereTheWayLeavesTheRoad() {
        writeFile(
            "farm.gpx",
            "<gpx><trk><trkseg><trkpt lat='51.5' lon='1.991'/><trkpt lat='51.5' lon='1.9935'/>"
            "<trkpt lat='51.51' lon='1.9935'/></trkseg></trk></gpx>");
        open("farm.gpx");
        QFile::remove(m_stick.filePath("farm.gpx"));
        clickButton("Follow as it is");
        QTRY_COMPARE(route().status, RouteStatus::Done);
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        startTrip();
        if (QTest::currentTestFailed()) return;
        const auto *hint = m_layout->findChild<QQuickItem *>("noRoute");
        QVERIFY(hint);
        QTRY_VERIFY(hint->property("line").toString().startsWith("The way leaves the road in "));
        QTRY_VERIFY(hint->isVisible());
    }

    void calculatesARoute() {
        open("forest.gpx");
        clickButton("Calculate a route");
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        QTRY_COMPARE(route().status, RouteStatus::Done);
        const std::vector<RouteWaypoint> stops = destinations();
        QVERIFY(std::ranges::none_of(stops, [](const RouteWaypoint &stop) { return stop.way != nullptr; }));
        /* it needs one so that it doesn't use the fastest road */
        QCOMPARE_GE(stops.size(), 2);
        QCOMPARE_LE(stops.size(), 4);
        QCOMPARE(stops.back().description, "Forest Tour");
        QCOMPARE_GT(route().route->totalDistance, 8200);

        open("plan.gpx");
        QCOMPARE(m_tours->entries()[0].toMap()["canFollow"].toBool(), false);
        clickButton("Calculate a route");
        QTRY_COMPARE(destinations().size(), 2); /* the vehicle is at the first one */
        QCOMPARE(destinations()[0].description, "Oak");
        QCOMPARE(destinations()[1].description, "East Village");
    }

    /** The lines between them aren't a track, however many there are */
    void keepsAllPlannedStops() {
        const auto plan = [](int count, double step) {
            QByteArray ret = "<gpx version='1.1' xmlns='http://www.topografix.com/GPX/1/1'><rte><name>Post</name>";
            for (int i = 0; i < count; i++)
                ret += "<rtept lat='51.5' lon='" + QByteArray::number(1.995 + (i % 30) * step, 'f', 5) +
                       "'><name>House " + QByteArray::number(i + 1) + "</name></rtept>";
            return ret + "</rte></gpx>";
        };
        writeFile("many.gpx", plan(30, 0.0035));
        open("many.gpx");
        QCOMPARE(m_tours->entries()[0].toMap()["canFollow"].toBool(), false);
        clickButton("Calculate a route");
        QTRY_COMPARE(destinations().size(), 30);
        for (int i = 0; i < 30; i++) QCOMPARE(destinations()[i].description, QString("House %1").arg(i + 1));
        QTRY_COMPARE(route().status, RouteStatus::Done);
        QVERIFY(m_layout->findChild<QQuickItem *>("noRoute")->property("news").toString().isEmpty());

        /* more than a router can take */
        writeFile("many.gpx", plan(120, 0.0035));
        open("many.gpx");
        clickButton("Calculate a route");
        QTRY_COMPARE(destinations().size(), 80);
        QCOMPARE(destinations().back().description, "House 80");
        QTRY_VERIFY(findText("The route only has the first 80 of 120 stops"));
        QFile::remove(m_stick.filePath("many.gpx"));
    }

    void savesThePlacesOnce() {
        open("forest.gpx");
        clickText("Places: 2");
        QTRY_COMPARE(m_tours->current(), 1);
        QTRY_COMPARE(shownLines(), 2);
        const auto pins = [&] {
            return std::ranges::count_if(GuiFixture::findItems(m_layout, "MapPin"), [](const QQuickItem *pin) {
                return pin->objectName() == "tourPin" && pin->isVisible();
            });
        };
        QTRY_COMPARE(pins(), 2);
        clickButton("Save the places as favourites");
        QTRY_VERIFY(!m_tours->isBusy() && !m_tours->message().isEmpty());
        QCOMPARE(m_tours->message(), "2 places are now in the folder \"forest\" of your favourites");
        QCOMPARE(m_navit->getBookmarks().favourites().size(), 2);
        QCOMPARE(m_navit->getBookmarks().favourites()[1].label, "Inn & Garden");
        QCOMPARE(m_navit->getBookmarks().favourites()[1].folder, "forest");
        clickButton("Save the places as favourites");
        QTRY_COMPARE(m_tours->message(), "All of these places are favourites already");
        QCOMPARE(m_navit->getBookmarks().favourites().size(), 2);
        QCOMPARE(m_navit->getBookmarks().removeFolder("forest"), 2);
        clickButton("md-arrow-back.svg");
        QTRY_COMPARE(pins(), 0);
    }

    void tellsWhatIsWrong() {
        open("damaged.gpx");
        QCOMPARE(m_tours->page(), TourController::Content);
        QVERIFY(findText("The file is damaged. This is what comes before the mistake."));
        QCOMPARE(m_tours->entries().size(), 2);
        open("notes.gpx");
        QTRY_COMPARE(m_tours->page(), TourController::Nothing);
        QTRY_VERIFY(findText("This isn't a file with places or tracks that Navit knows"));
        QVERIFY(!m_gui.findButton("Follow as it is"));
        open("missing.gpx");
        QTRY_VERIFY(findText("The file can't be read. Is the drive still there?"));
        clickButton("md-arrow-back.svg");
        QTRY_COMPARE(m_layout->state(), "");
    }

    /** What is written can be opened again, and is the same */
    void writesFiles() {
        QVERIFY(m_navit->getBookmarks().addFavourite({"Mill \"<A&B>\"", {51.48, 2.02}}));
        QVERIFY(
            m_navit->getBookmarks().addFavourite({QString::fromUtf8("Llyn y Fan Fach, \xE2\x98\x95"), {51.47, 2.03}}));
        open("forest.gpx");
        clickButton("Follow as it is");
        QTRY_COMPARE(route().status, RouteStatus::Done);
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        const std::shared_ptr<const RouteResult> before = route().route;
        startTrip();
        if (QTest::currentTestFailed()) return;
        QTRY_COMPARE(m_layout->state(), "");

        m_layout->setState("menuDrawerOpen");
        clickText("Routes and Tracks");
        clickButton("Write a file");

        QTRY_COMPARE(m_tours->exports().size(), 3);
        QTRY_COMPARE(m_tours->folders().size(), 1);
        for (const QSize size : {QSize(480, 800), QSize(1280, 720), QSize(800, 480)}) {
            checkLayout(size);
            if (QTest::currentTestFailed()) return;
        }
        const auto *notice = m_sheet->findChild<QQuickItem *>("tourNotice");
        QVERIFY(notice && notice->isVisible() && notice->property("text").toString().contains("where you live"));
        QVERIFY(notice->property("text").toString().contains("Current route: It contains the place where you have"));
        QVERIFY(!notice->property("truncated").toBool());
        const auto write = [&](const char *kind, TourFile &file) {
            const QStringList known = QDir(m_stick.path()).entryList(QDir::Files);
            const auto find = [&]() -> QQuickItem * {
                for (QQuickItem *button : GuiFixture::findItems(m_sheet, "ThemeButton"))
                    if (button->objectName() == QString("export-") + kind) return button;
                return nullptr;
            };
            m_gui.clickSettled(find, kind);
            QTRY_VERIFY(!m_tours->isBusy());
            QVERIFY2(m_tours->message().startsWith("Saved as "), qPrintable(m_tours->message()));
            QStringList files = QDir(m_stick.path()).entryList(QDir::Files);
            for (const QString &name : known) files.removeOne(name);
            QCOMPARE(files.size(), 1);
            QCOMPARE(m_tours->message(), "Saved as " + files[0]);
            file = read_tour_file(m_stick.filePath(files[0]));
            QCOMPARE(file.problem, TourFile::Problem::None);
        };
        TourFile file;
        write("favourites", file);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(file.places.size(), 2);
        const QList<SavedPlace> favourites = m_navit->getBookmarks().favourites();
        for (int i = 0; i < 2; i++) {
            QCOMPARE(file.places[i].name, favourites[i].label);
            QVERIFY(favourites[i].isAt(file.places[i].position));
        }
        write("route", file);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(file.tours.size(), 2);
        QCOMPARE(file.tours[0].kind, Tour::Kind::Route);
        QCOMPARE(file.tours[0].stops.back().name, "Forest Tour");
        QCOMPARE_LT(std::abs(file.tours[1].length() - before->totalDistance), 30);
        write("drive", file);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(file.tours.size(), 1);
        QCOMPARE_GE(file.tours[0].points(), 2);
        for (const std::vector<GeoCoord> &line : file.tours[0].lines) {
            QCOMPARE_GE(line.size(), 2);
            QCOMPARE_LT(std::abs(line.front().lng - line.back().lng), 0.001);
        }

        /* the trip goes on, and its file is there now */
        QVERIFY(isStarted());
        clickButton("md-arrow-back.svg");
        QTRY_COMPARE(m_tours->files().size(), 7);
        for (const SavedPlace &place : favourites) {
            Q_UNUSED(place)
            m_navit->getBookmarks().removeFavourite(0);
        }
    }

    /** The driver has no time for it */
    void isNotThereWhileDriving() {
        open("forest.gpx");
        QVERIFY(m_gui.setVehicle("Moving"));
        QTRY_COMPARE(m_layout->state(), "");
        QCOMPARE(m_tours->page(), TourController::Closed);
        QCOMPARE(shownLines(), 0);
        QVERIFY(m_navit->getOpenRequests().add(m_stick.filePath("forest.gpx")));
        QTRY_VERIFY(findText("The file can be opened when parked"));
        QCOMPARE(m_layout->state(), "");
        QVERIFY(m_gui.setVehicle("Village"));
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
    TestTourGui test;
    return QTest::qExec(&test, argc, argv);
}

#include "testTourGui.moc"
