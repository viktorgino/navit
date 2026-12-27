#include "graphics/gui/drivingstate.h"
#include "graphics/gui/mapscontroller.h"
#include "graphics/gui/navitregionsmodel.h"
#include "gui_fixture.h"
#include "map_offer.h"

/** In ms, for what has to happen. It is only that long if something is wrong. */
static constexpr int long_time = 30000 * slower;

/** The whole program without a map, until there is one */
class TestFirstMap : public QObject {
    Q_OBJECT

    GuiFixture m_gui;
    MapOffer m_offer;
    std::unique_ptr<MapManager> m_manager; /**< Instead of the one of the program, it can use the server of the test */
    MapsController *m_maps = nullptr;
    QQuickItem *m_menu = nullptr, *m_hint = nullptr;

    QQuickItem *page() const { return GuiFixture::findItems(m_menu, "MapRegions").value(0); }
    static QQuickItem *findIn(QQuickItem *parent, const QByteArray &type, const QString &text) {
        for (QQuickItem *item : parent ? GuiFixture::findItems(parent, type) : QList<QQuickItem *>()) {
            if (item->isVisible() && item->property("text").toString() == text) return item;
        }
        return nullptr;
    }
    QQuickItem *findText(const QString &text) const { return findIn(m_gui.layout, "QQuickText", text); }
    void clickText(const QString &text) {
        m_gui.clickSettled([&] { return findText(text); }, qPrintable(text));
    }
    void clickButton(const QString &name) {
        m_gui.clickSettled([&] { return m_gui.findButton(name); }, qPrintable(name));
    }
    /** A list only has the rows that can be seen */
    void showRow(const QString &key) {
        QVERIFY(page());
        auto *model = page()->findChild<NavitRegionsModel *>();
        auto *list = page()->findChild<QQuickItem *>("mapRegions");
        QVERIFY(model && list);
        QTRY_VERIFY2(model->rowOf(key) >= 0, qPrintable(key));
        QVERIFY(QMetaObject::invokeMethod(
            list, "positionViewAtIndex", Q_ARG(int, model->rowOf(key)), Q_ARG(int, 1 /* in the middle */)));
    }
    MapState state(const QString &region) const {
        const auto found = m_manager->region(region);
        return found ? found->state : MapState::Available;
    }
    void useMaps(const std::vector<MapOptions> &options) {
        m_gui.navit->setMaps(MapCollection::open(options));
        CoreThread::run([] {}, true);
    }

   private slots:
    void initTestCase() {
        m_offer.addExamples(2026110101);
        const auto write = [this](const char *name, double speed) {
            std::vector<PositionRecord> records;
            for (int i = 0; i < 20; i++) {
                PositionRecord record;
                /* in Cardiff */
                record.fix = {
                    .coord = {51.48 + 0.00005 * i, -3.18},
                    .speed = speed,
                    .direction = 0,
                    .valid = true,
                    .timestampSecs = 1718966400 + i};
                records.push_back(record);
            }
            m_gui.writeTrack(name, records);
        };
        write("parked.nmea", 0);
        write("moving.nmea", 55);
        m_gui.start([this](QJsonObject &config) {
            config["mapsets"] = QJsonArray();
            QJsonArray vehicles;
            for (const char *name : {"parked", "moving"}) {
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
        });
        if (QTest::currentTestFailed()) return;
        m_maps = m_gui.layout->findChild<MapsController *>();
        m_menu = m_gui.findItem("MenuDrawer");
        m_hint = m_gui.findItem("NoMapHint");
        QVERIFY(m_maps && m_menu && m_hint);
        QVERIFY2(m_gui.navit->getMapManager(), "There is a folder for maps in the fixture");
        QVERIFY(m_maps->isAvailable());
    }

    /** It is there each time that there is no map, but nobody sees it for a moment at the start */
    void hintWaits() {
        MapsController maps;
        maps.setPatience(long_time);
        maps.setNavit(m_maps->navit());
        QTRY_VERIFY_WITH_TIMEOUT(m_gui.navit->getMapManager()->isLoaded(), long_time);
        QTRY_VERIFY_WITH_TIMEOUT(m_hint->isVisible(), long_time);
        QVERIFY2(!maps.hasNoMaps(), "It has to wait");

        MapsController impatient;
        impatient.setPatience(0);
        impatient.setNavit(m_maps->navit());
        QTRY_VERIFY(impatient.hasNoMaps());
        useMaps({{.type = "binfile", .path = m_gui.dir.filePath("map.bin")}});
        QTRY_VERIFY(!impatient.hasNoMaps());
        QTRY_VERIFY(!m_hint->isVisible());
        MapsController next;
        next.setPatience(0);
        next.setNavit(m_maps->navit());
        QTest::qWait(100);
        QVERIFY(!next.hasNoMaps());
        useMaps({});
        QTRY_VERIFY_WITH_TIMEOUT(m_hint->isVisible(), long_time);
    }

    /** It isn't the first map that is missing */
    void hintNamesTheMissingCard() {
        MapManagerOptions options = m_offer.options();
        options.store.may_create_folder = false;
        options.settings_file = m_gui.dir.filePath("with-card.json");
        MapSettings settings;
        settings.maps["gb-wls"] = {.names = {{"en", "Wales"}}, .build = 1767225600, .size = 1000};
        settings.maps_folder = m_gui.dir.filePath("card/navit-maps");
        QVERIFY(settings.write(options.settings_file));
        m_manager = std::make_unique<MapManager>(settings.maps_folder, options);
        m_maps->setManager(m_manager.get());
        QTRY_VERIFY_WITH_TIMEOUT(m_manager->isLoaded() && m_manager->isStorageMissing(), long_time);
        QTRY_VERIFY_WITH_TIMEOUT(m_hint->isVisible() && findText("There is no map now"), long_time);
        QVERIFY(findText("The card with the maps is missing"));
        m_maps->setManager(nullptr);
        m_manager.reset();
    }

    /** From the hint to the map, with everything that the user has to do for it */
    void getsAMap() {
        m_manager = std::make_unique<MapManager>(m_gui.dir.filePath("installed"), m_offer.options());
        m_maps->setManager(m_manager.get());
        QTRY_VERIFY_WITH_TIMEOUT(m_hint->isVisible(), long_time);
        QVERIFY(findText("There is no map yet"));
        clickButton("Choose a map");
        QTRY_VERIFY(page());
        QTest::qWait(100);
        QVERIFY2(m_offer.server.http.requests.isEmpty(), "Nobody has asked for that");

        clickButton("Show maps");
        QTRY_VERIFY_WITH_TIMEOUT(findText("These maps aren't from Navit"), long_time);
        const QString key = QString::fromLatin1(m_offer.server.key.open.toHex().first(4));
        const auto shows_key = [&] {
            return std::ranges::any_of(GuiFixture::findItems(page(), "QQuickText"), [&](const QQuickItem *item) {
                return item->isVisible() && item->property("text").toString().contains(key);
            });
        };
        QVERIFY(!shows_key());
        clickButton("Details");
        QTRY_VERIFY(shows_key());
        clickButton("Trust and use");
        showRow("all/gb");
        clickText("Great Britain");
        showRow("all/gb-wls");
        QTRY_VERIFY(findText("Wales"));

        /* it is found faster by its name */
        showRow("all");
        clickButton("md-search.svg");
        for (const char letter : {'c', 'y', 'm'}) QTest::keyClick(m_gui.window, letter);
        QTRY_VERIFY(findText("Wales") && !findText("Scotland"));
        m_offer.server.http.answers = {{}, {.silent_after = 100}};
        clickButton("Download");
        QTRY_COMPARE_WITH_TIMEOUT(int(state("gb-wls")), int(MapState::Downloading), long_time);
        clickButton("md-arrow-back.svg");

        /* everything else can be used while it is loaded */
        QTRY_VERIFY_WITH_TIMEOUT(m_maps->status().startsWith("Downloading Wales"), long_time);
        clickButton("md-arrow-back.svg");
        QTRY_VERIFY(m_menu->property("visible").toBool() && !page());
        QTRY_VERIFY(findText(m_maps->status()));
        clickButton("md-close.svg");
        QTRY_VERIFY(!m_menu->isVisible() && m_hint->isVisible());
        QTRY_VERIFY(findIn(m_hint, "QQuickText", m_maps->status()));
        clickButton("Show maps");
        clickButton("Pause");
        QVERIFY2(m_gui.isSettling(), "The second tap of a double tap would be for the button that is there now");
        clickButton("Continue");
        QTRY_COMPARE_WITH_TIMEOUT(int(state("gb-wls")), int(MapState::Installed), long_time);
        QVERIFY(findText("Wales"));

        /* that is done by the MapSwapper in the program */
        useMaps({{.type = "package", .path = m_gui.dir.filePath("installed")}});
        QCOMPARE(m_gui.navit->getMaps().all().size(), 1u);
        clickButton("md-close.svg");
        QTRY_COMPARE(m_gui.layout->state(), "");
        QVERIFY(!m_hint->isVisible());
        QVERIFY2(m_maps->status().isEmpty(), "It was seen on the page");
    }

    /** The map stays until the user has answered */
    void deletesAMap() {
        QVERIFY(m_manager);
        QTRY_VERIFY(!page()); /* it disappears together with the drawer */
        m_gui.layout->setState("menuDrawerOpen");
        QTRY_COMPARE(m_menu->x() + m_menu->width(), m_gui.layout->width());
        clickText("Maps");
        QTRY_VERIFY(page());
        clickText("Wales");
        clickButton("Delete");
        QTRY_VERIFY(findText("Delete the map of Wales?"));
        clickButton("Keep");
        QVERIFY(!findText("Delete the map of Wales?"));
        QVERIFY2(m_gui.isSettling(), "A second tap isn't for the list that was behind the question");
        QCOMPARE(int(state("gb-wls")), int(MapState::Installed));
        clickButton("Delete");
        QTRY_VERIFY(findText("Delete the map of Wales?"));
        /* the button in the question, and not the one behind it */
        const auto accept = [this] {
            for (QQuickItem *question : GuiFixture::findItems(page(), "MapsQuestion")) {
                if (question->isVisible()) return findIn(question, "ThemeButton", "Delete");
            }
            return static_cast<QQuickItem *>(nullptr);
        };
        m_gui.clickSettled(accept, "Delete");
        QTRY_COMPARE_WITH_TIMEOUT(int(state("gb-wls")), int(MapState::Available), long_time);
        QTRY_VERIFY(findText("There is no map yet."));
    }

    /** The driver has something else to do. What is loaded goes on. */
    void notWhileDriving() {
        auto *driving = m_gui.layout->findChild<DrivingState *>();
        QVERIFY(driving && page());
        m_offer.server.http.answers = {{}, {.silent_after = 100}};
        QVERIFY(m_manager->install("gb-wls"));
        QTRY_COMPARE_WITH_TIMEOUT(int(state("gb-wls")), int(MapState::Downloading), long_time);
        QVERIFY(m_gui.navit->setVehicle("moving"));
        QTRY_VERIFY(driving->isReduced());
        QTRY_VERIFY(findText("Available when parked"));
        QVERIFY(!findText("Wales"));
        clickButton("md-arrow-back.svg");
        QTRY_VERIFY(!page() && findText("Maps"));
        QVERIFY(!findText("Maps")->isEnabled());
        QVERIFY(m_maps->isBusy());
        QVERIFY(m_gui.navit->setVehicle("parked"));
        QTRY_VERIFY(!driving->isReduced());
        m_manager->cancel("gb-wls");
        QTRY_COMPARE_WITH_TIMEOUT(int(state("gb-wls")), int(MapState::Available), long_time);
    }

    void hasNoWarnings() { QVERIFY2(m_gui.warnings.isEmpty(), qPrintable(m_gui.warnings.join('\n'))); }

    void cleanupTestCase() {
        if (m_maps) m_maps->setManager(nullptr);
        m_manager.reset();
        m_gui.stop();
    }
};

int main(int argc, char **argv) {
    GuiFixture::prepareEnvironment();
    qputenv("LC_ALL", "en_GB");
    QGuiApplication app(argc, argv);
    GuiFixture::prepareApplication(app);
    TestFirstMap test;
    return QTest::qExec(&test, argc, argv);
}

#include "testFirstMap.moc"
