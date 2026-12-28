/**
 * @file
 * @brief Links to places in the whole program: opened from outside, and in the search field
 */

#include <QSignalSpy>
#include <algorithm>

#include "core/core_thread.h"
#include "core/geometry.h"
#include "core/open_requests.h"
#include "graphics/gui/linkcontroller.h"
#include "graphics/gui/placecontroller.h"
#include "graphics/gui/searchcontroller.h"
#include "gui_fixture.h"
#include "index_map.h"
#ifdef NAVIT_ENABLE_DOWNLOADS
#include "file_server.h"
#endif

class TestLinkGui : public QObject {
    Q_OBJECT

    GuiFixture m_gui;
    Navit *m_navit = nullptr;
    QQuickItem *m_layout = nullptr, *m_drawer = nullptr, *m_sheet = nullptr;
    NavitResultsModel *m_results = nullptr;
    PlaceController *m_place = nullptr;
    LinkController *m_links = nullptr;
    std::vector<Map> m_binfile; /**< It only has the search step by step */

    void setMaps(std::vector<Map> maps) {
        const bool available = std::ranges::any_of(maps, [](const Map &map) { return map.driver().placeIndex(); });
        m_navit->setMaps(MapCollection(std::move(maps)));
        QTRY_COMPARE(m_results->isAvailable(), available);
    }
    static Map package() {
        return IndexMap::package(IndexMap::sampleTown(), "Sampleland", {.lat = 47.6, .lng = 11}, 1);
    }

    /** Like the command line does it */
    void open(const QString &text) const {
        QVERIFY(m_navit->getOpenRequests().add(text));
        /* it is taken in a moment, and not while the test does something else */
        QCoreApplication::sendPostedEvents(m_links);
    }

    QQuickItem *findText(const QString &text) const {
        for (QQuickItem *item : GuiFixture::findItems(m_layout, "QQuickText")) {
            if (item->isVisible() && item->property("text").toString() == text) return item;
        }
        return nullptr;
    }
    QQuickItem *findRow(const QString &name) const {
        for (QQuickItem *row : GuiFixture::findItems(m_drawer, "PlaceRow")) {
            if (row->isVisible() && row->property("name").toString() == name) return row;
        }
        return nullptr;
    }
    void clickButton(const char *name) const {
        m_gui.clickSettled([&] { return m_gui.findButton(name); }, name);
    }
    void clickRow(const char *name) const {
        m_gui.clickSettled([&] { return findRow(name); }, name);
    }
    /** Somebody pastes a text into the open field */
    void paste(const QString &text) const {
        GuiFixture::findItems(m_drawer, "TextField").value(0)->setProperty("text", text);
    }
    void openField() const {
        m_layout->setState("searchDrawerOpen");
        QTRY_COMPARE(m_drawer->x(), 0);
        QVERIFY(QMetaObject::invokeMethod(m_drawer, "open"));
        QTRY_COMPARE(m_layout->state(), "searchDrawerSearchActive");
    }

    void checkCard(const QString &title, double lat, double lng) const {
        QTRY_VERIFY(m_sheet->isVisible());
        QTRY_VERIFY(!m_drawer->isVisible());
        if (!title.isEmpty()) QTRY_VERIFY(findText(title));
        const Point2i point = from_geo(projection_mg, {lat, lng}).value();
        QVERIFY((m_place->coordinate() - QPoint(point.x, point.y)).manhattanLength() < 3);
        /* a link is never a destination */
        QCOMPARE(m_gui.destinationCount(), 0);
        QCOMPARE(m_links->state(), LinkController::Idle);
    }

   private slots:
    void initTestCase() {
        PositionRecord record;
        record.fix = {
            .coord = {48.1012, 11.503}, .speed = 0, .direction = 0, .valid = true, .timestampSecs = 1718966400};
        m_gui.writeTrack("parked.nmea", {record});
        m_gui.start([this](QJsonObject &config) {
            config["vehicle"] = QJsonArray{QJsonObject{
                {"name", "Parked"},
                {"enabled", true},
                {"active", 1},
                {"profilename", "car"},
                {"source", "file:" + m_gui.dir.filePath("parked.nmea")},
                {"interval", 50},
                {"follow", 1},
            }};
            config["driving_restrictions"] = QJsonObject{{"enabled", true}};
            m_gui.addSearchWords();
        });
        if (QTest::currentTestFailed()) return;
        m_navit = m_gui.navit.get();
        m_layout = m_gui.layout;
        m_drawer = m_gui.findItem("SearchDrawer");
        m_sheet = m_gui.findItem("PlaceSheet");
        m_results = m_drawer->findChild<SearchController *>()->results();
        m_links = m_layout->findChild<LinkController *>();
        m_place = m_sheet->property("place").value<PlaceController *>();
        QVERIFY(m_links && m_place);
        const MapCollection maps = m_navit->getMaps();
        m_binfile.assign(maps.all().begin(), maps.all().end());
        QTRY_VERIFY(m_navit->getVehicleState().valid);
    }

    void init() {
        m_gui.window->resize(800, 480);
        m_links->close();
        QVERIFY(QMetaObject::invokeMethod(m_layout, "leavePlace"));
        QVERIFY(QMetaObject::invokeMethod(m_drawer, "close"));
        QVERIFY(QMetaObject::invokeMethod(m_drawer, "forgetAddress"));
        m_layout->setState("");
        QTRY_VERIFY(!m_drawer->isVisible());
        setMaps({package()});
    }

    void opensThePlace_data() {
        QTest::addColumn<QString>("link");
        QTest::addColumn<QString>("title");
        QTest::addColumn<QString>("notice");
        QTest::newRow("position") << "geo:48.1015,11.5030" << "" << "";
        QTest::newRow("name") << "geo:0,0?q=48.1015,11.5030(Old%20Mill)" << "Old Mill" << "";
        QTest::newRow("website") << "https://www.google.com/maps/place/Old+Mill/@48.10,11.50,17z/data=!3m1!4b1!4m5!"
                                    "3m4!1s0x0:0x0!8m2!3d48.1015!4d11.5030"
                                 << "Old Mill" << "";
        QTest::newRow("in a text")
            << "Shall we meet here? https://www.openstreetmap.org/?mlat=48.1015&mlon=11.5030 At 8!"
            << "" << "";
        QTest::newRow("route") << "https://www.google.com/maps/dir/48.2,11.6/48.1015,11.5030" << ""
                               << "Only the destination of the route";
        QTest::newRow("markup") << "geo:0,0?q=48.1015,11.5030(<b>Old</b><img src='x'>)" << "<b>Old</b><img src='x'>"
                                << "";
    }
    void opensThePlace() {
        QFETCH(QString, link);
        QFETCH(QString, title);
        QFETCH(QString, notice);
        open(link);
        checkCard(title, 48.1015, 11.5030);
        QCOMPARE(findText("Only the destination of the route") != nullptr, !notice.isEmpty());
        /* another place for one of them doesn't keep the notice */
        open("geo:48.1016,11.5031");
        QTRY_VERIFY(!findText("Only the destination of the route"));
        checkCard("", 48.1016, 11.5031);
    }

    /** Whatever is open, the place is in front of it */
    void fromAnywhere() {
        openField();
        open("geo:0,0?q=48.1015,11.5030(Mill)");
        checkCard("Mill", 48.1015, 11.5030);
        m_layout->setState("menuDrawerOpen");
        open("geo:0,0?q=48.1016,11.5030(Farm)");
        checkCard("Farm", 48.1016, 11.5030);
        QCOMPARE(m_layout->state(), "");
        /* only the last one counts */
        QVERIFY(m_navit->getOpenRequests().add("geo:0,0?q=48.1015,11.5030(Mill)"));
        open("geo:0,0?q=48.1016,11.5030(Farm)");
        checkCard("Farm", 48.1016, 11.5030);
    }

    /** Only an address: the user chooses from the results */
    void searchesForTheText() {
        open("geo:0,0?q=Harbour%20Fuels");
        QTRY_VERIFY(m_drawer->isVisible());
        QTRY_VERIFY(findRow("Harbour Fuels"));
        QCOMPARE(m_results->text(), "Harbour Fuels");
        QVERIFY(!m_sheet->isVisible());
        QCOMPARE(m_gui.destinationCount(), 0);
        /* the user has to know that the way to it is missing */
        open("https://www.google.com/maps/dir/?api=1&origin=Neudorf+1&destination=Mill%20Garage");
        QTRY_VERIFY(findRow("Mill Garage"));
        clickRow("Mill Garage");
        QTRY_VERIFY(m_sheet->isVisible());
        QTRY_VERIFY(m_place->kind().startsWith("Only the destination of the route"));
    }

    /** The link only says where the map was when somebody has searched for something */
    void searchesAroundTheView() {
        const Point2i town = from_geo(projection_mg, {48.1015, 11.5030}).value();
        for (const char *link :
             {"https://www.google.com/maps/search/Harbour+Fuels/@48.05,11.40,14z",
              "https://maps.apple.com/?q=Harbour+Fuels&sll=48.05,11.40"}) {
            open(link);
            QTRY_VERIFY(findRow("Harbour Fuels"));
            clickRow("Harbour Fuels");
            QTRY_VERIFY(m_sheet->isVisible());
            const QPoint found = m_place->coordinate();
            QCOMPARE_LT(map_distance(projection_mg, town, {found.x(), found.y()}), 3000);
        }
    }

    /** The user is about to tell where he lives, and a link comes from somewhere else. Only he can say that it is it.
     */
    void neverBecomesTheHome() {
        const auto choose = [&] {
            m_layout->setState("searchDrawerOpen");
            QVERIFY(QMetaObject::invokeMethod(m_drawer, "choose", Q_ARG(QVariant, "home")));
            QTRY_COMPARE(m_drawer->property("choosing").toString(), "home");
        };
        BookmarksStore &saved = m_navit->getBookmarks();
        QVERIFY(!saved.home());
        choose();
        open("geo:0,0?q=48.1015,11.5030(Somewhere)");
        checkCard("Somewhere", 48.1015, 11.5030);
        QVERIFY(!m_gui.findButton("Save as home"));
        choose();
        open("geo:0,0?q=Harbour%20Fuels");
        QTRY_VERIFY(findRow("Harbour Fuels"));
        clickRow("Harbour Fuels");
        QTRY_VERIFY(m_sheet->isVisible());
        QVERIFY(m_layout->setProperty("choosingOnMap", "home"));
        open("geo:0,0?q=48.1016,11.5030(Farm)");
        checkCard("Farm", 48.1016, 11.5030);
        QVERIFY(!m_gui.findButton("Save as home"));
        QTest::qWait(300);
        QVERIFY(!saved.home());

        /* the same link is an answer if it is typed there */
        choose();
        paste("geo:0,0?q=48.1015,11.5030(Old%20Mill)");
        QTRY_VERIFY(findRow("Old Mill"));
        clickRow("Old Mill");
        QTRY_VERIFY(saved.home());
        QCOMPARE(saved.home()->label, "Old Mill");
        saved.setHome({});
    }

    void unknownLink() {
        open("https://example.org/somewhere");
        QTRY_COMPARE(m_links->state(), LinkController::Failed);
        QTRY_VERIFY(findText("Navit doesn't know a place for this link"));
        clickButton("Close");
        QCOMPARE(m_links->state(), LinkController::Idle);
        open("https://example.org/somewhere");
        QTRY_COMPARE(m_links->state(), LinkController::Failed);
        open("geo:48.1015,11.5030");
        checkCard("", 48.1015, 11.5030);
    }

    void aFileOfAnotherComputer() {
        QSignalSpy requested(m_links, SIGNAL(fileRequested(QString)));
        open("file:////server.invalid/tours/conwy.gpx");
        QTRY_VERIFY(findText("Navit only opens files on this computer. Copy the file to it first."));
        QCOMPARE(requested.size(), 0);
        clickButton("Close");
    }

    void aFile() {
        QSignalSpy requested(m_links, SIGNAL(fileRequested(QString)));
        open("C:/Tours/Conwy.gpx");
        QTRY_COMPARE(requested.size(), 1);
        QCOMPARE(requested[0][0].toString(), "C:/Tours/Conwy.gpx");
        /* what happens with one that is there is in testTourGui.cpp */
        QTRY_COMPARE(m_layout->state(), "tourOpen");
        open("geo:48.1015,11.5030");
        checkCard("", 48.1015, 11.5030);
        QCOMPARE(m_layout->state(), "");
    }

    /** One result at the top, it is the place */
    void pastedIntoTheField() {
        openField();
        paste("Look: https://maps.apple.com/?ll=48.1015,11.5030&q=Old%20Mill");
        QTRY_VERIFY(findRow("Old Mill"));
        QCOMPARE(m_results->rowCount(), 1);
        clickRow("Old Mill");
        checkCard("Old Mill", 48.1015, 11.5030);
    }

    /** The maps without an index are searched step by step, a link works there, too */
    void inTheStepByStepSearch() {
        setMaps(m_binfile);
        openField();
        QCOMPARE(m_drawer->state(), "searchOpen");
        QVERIFY(!findRow("Open this link"));
        paste("geo:0,0?q=48.1015,11.5030(Old%20Mill)");
        QTRY_VERIFY(findRow("Open this link"));
        clickRow("Open this link");
        checkCard("Old Mill", 48.1015, 11.5030);
    }

#ifdef NAVIT_ENABLE_DOWNLOADS
    /** The website is only asked after a yes, and only once for each link */
    void shortLinks() {
        FileServer server;
        server.usual = {
            .status = 302,
            .headers = {
                "Location: https://www.google.com/maps/place/Old+Mill/@48.1,11.5,17z/data=!3d48.1015!4d11.5030"}};
        /* another thread uses it */
        const quint16 port = server.port();
        m_links->setServer(
            [address = server.url("")](const QUrl &link) { return address.resolved(QUrl(link.path())); });
        const QString link = "https://maps.app.goo.gl/AbC123";
        open(link);
        QTRY_COMPARE(m_links->state(), LinkController::Asking);
        for (const QSize size : {QSize(1280, 720), QSize(480, 800), QSize(800, 480)}) {
            m_gui.window->resize(size);
            QTRY_COMPARE(m_layout->size().toSize(), size);
            QTRY_VERIFY(!m_gui.isSettling());
            m_gui.window->grabWindow();
            const QQuickItem *text = findText("This link has to be looked up at Google. Open it?");
            QVERIFY(text && !text->property("truncated").toBool());
            for (const char *button : {"Cancel", "Open link"}) {
                QVERIFY(m_gui.findButton(button));
                QVERIFY(QRectF({}, size).contains(GuiFixture::rect(m_gui.findButton(button))));
            }
        }
        clickButton("Cancel");
        QCOMPARE(m_links->state(), LinkController::Idle);
        QVERIFY(!m_sheet->isVisible());
        QCOMPARE(server.requests.size(), 0);

        open(link);
        QTRY_COMPARE(m_links->state(), LinkController::Asking);
        clickButton("Open link");
        checkCard("Old Mill", 48.1015, 11.5030);
        QCOMPARE(server.requests.size(), 1);
        /* the answer is known now */
        open(link);
        QTRY_VERIFY(m_sheet->isVisible());
        checkCard("Old Mill", 48.1015, 11.5030);
        QCOMPARE(server.requests.size(), 1);

        /* the row in the results is the question */
        openField();
        paste("https://maps.app.goo.gl/XyZ");
        QTRY_VERIFY(findRow("Open this link"));
        QCOMPARE(findRow("Open this link")->property("detail").toString(), "It has to be looked up at Google");
        QTest::qWait(300); /* longer than the search waits */
        QCOMPARE(server.requests.size(), 1);
        clickRow("Open this link");
        checkCard("Old Mill", 48.1015, 11.5030);
        QCOMPARE(server.requests.size(), 2);

        server.stop();
        open("https://maps.app.goo.gl/Other");
        QTRY_COMPARE(m_links->state(), LinkController::Asking);
        clickButton("Open link");
        QTRY_VERIFY(findText("The link can't be looked up without a connection to the internet"));
        QVERIFY(server.start(port));
        clickButton("Close");
        server.usual = {.status = 404};
        open("https://maps.app.goo.gl/Other");
        QTRY_COMPARE(m_links->state(), LinkController::Asking);
        clickButton("Open link");
        QTRY_VERIFY(findText("Google doesn't know a place for this link"));
        clickButton("Close");
        QCOMPARE(m_links->state(), LinkController::Idle);
    }
#endif

    void cleanupTestCase() {
        QVERIFY2(m_gui.warnings.isEmpty(), qPrintable(m_gui.warnings.join('\n')));
        m_gui.stop();
    }
};

int main(int argc, char *argv[]) {
    GuiFixture::prepareEnvironment();
    QGuiApplication app(argc, argv);
    GuiFixture::prepareApplication(app);
    TestLinkGui test;
    return QTest::qExec(&test, argc, argv);
}

#include "testLinkGui.moc"
