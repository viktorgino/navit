#include <QAnimationDriver>
#include <QDir>
#include <QQmlProperty>
#include <QSignalSpy>
#include <QStyleHints>

#include "core/bookmarks_store.h"
#include "core/router.h"
#include "graphics/navitcontroller.h"
#include "gui_fixture.h"

/** Animations only move when the test wants it, so that nobody has to wait for them */
class ManualAnimations : public QAnimationDriver {
    qint64 m_time = 0;

   public:
    void advance() override {
        m_time += 100;
        advanceAnimation();
    }
    qint64 elapsed() const override { return m_time; }
};

/**
 * Shows all screens of the user interface in several sizes, by day and night
 *
 * Set NAVIT_TEST_SCREENSHOTS to a folder to save pictures of them. They are always the same: there is one position, and
 * what depends on the clock is replaced.
 */
class TestScreens : public QObject {
    Q_OBJECT

    /** A screen of a vehicle */
    struct Display {
        QSize size;
        double density; /**< Pixels per millimetre */
    };
    static constexpr Display displays[] = {
        {{800, 480}, 5.2},   /* 7 inches */
        {{1024, 600}, 6.7},  /* 7 inches */
        {{1280, 720}, 5.7},  /* 10 inches */
        {{1920, 1080}, 7.1}, /* 12 inches */
    };

    GuiFixture m_gui;
    ManualAnimations m_animations;
    QQuickItem *m_layout = nullptr;
    QObject *m_theme = nullptr;
    QString m_pictures; /**< The folder for them, empty to save none */

    QQuickItem *item(const QByteArray &type) const { return m_gui.findItem(type); }

    void finishAnimations() {
        for (int i = 0; i < 10; i++) {
            QCoreApplication::processEvents();
            m_animations.advance();
        }
        QCoreApplication::processEvents();
    }

    void setSize(const Display &display) {
        m_theme->setProperty("density", display.density);
        m_gui.window->resize(display.size);
        QTRY_COMPARE(QSize(m_gui.navit->get_width(), m_gui.navit->get_height()), display.size);
    }

    /** Show the same part of the map each time, whatever happened before */
    void setMap() {
        struct pcoord center = GuiFixture::place(48.0995, 11.5005);
        m_gui.navit->setAutozoomActive(false);
        m_gui.navit->zoom_level(3, nullptr);
        m_gui.navit->set_center(&center, 0);
    }

    /** Record the screen as it is now, in all sizes */
    void show(const char *name) {
        m_gui.window->grabWindow(); /* some animations start with the next picture */
        finishAnimations();
        const QString current = m_gui.navit->getCurrentLayout()->getName();
        for (const char *layout : {"Car", "Car-dark"}) {
            m_gui.navit->set_layout_by_name(layout);
            for (const Display &display : displays) {
                setSize(display);
                if (QTest::currentTestFailed()) return;
                setMap();
                finishAnimations();
                if (!m_pictures.isEmpty()) savePicture(name);
            }
        }
        m_gui.navit->set_layout_by_name(current);
        setSize(displays[0]);
        finishAnimations();
    }

    void savePicture(const QString &name) {
        /* the map is drawn by another thread */
        QSignalSpy updated(NavitController::create(nullptr, nullptr), SIGNAL(mapUpdated(qlonglong)));
        while (updated.wait(150)) {
        }
        const QImage picture = m_gui.window->grabWindow();
        const QString file = QString("%1/%2-%3x%4-%5.png")
                                 .arg(m_pictures, name)
                                 .arg(picture.width())
                                 .arg(picture.height())
                                 .arg(m_theme->property("dark").toBool() ? "night" : "day");
        QVERIFY2(picture.save(file), qPrintable(file));
    }

    /** Close everything that is above the map */
    void reset() {
        for (QObject *popup : m_layout->findChildren<QObject *>()) {
            if (popup->inherits("QQuickPopup")) QVERIFY(QMetaObject::invokeMethod(popup, "close"));
        }
        QVERIFY(QMetaObject::invokeMethod(item("MenuDrawer"), "close"));
        QVERIFY(QMetaObject::invokeMethod(item("SearchDrawer"), "close"));
        m_layout->setState("");
        finishAnimations();
    }

    QQuickItem *findText(const QString &text) const {
        for (QQuickItem *item : GuiFixture::findItems(m_layout, "QQuickText")) {
            if (item->property("text").toString() == text) return item;
        }
        return nullptr;
    }

    QObject *searchController() const {
        for (QObject *object : item("SearchDrawer")->findChildren<QObject *>()) {
            if (object->inherits("SearchController")) return object;
        }
        return nullptr;
    }

    /** Set a property and remove its binding */
    void replace(const QByteArray &type, const QString &property, const QVariant &value) {
        QVERIFY(QQmlProperty::write(item(type), property, value));
    }

    void click(QQuickItem *item) {
        QTest::mouseClick(m_gui.window, Qt::LeftButton, {}, item->mapToScene(item->boundingRect().center()).toPoint());
        finishAnimations();
    }

   private slots:
    void initTestCase() {
        m_pictures = qEnvironmentVariable("NAVIT_TEST_SCREENSHOTS");
        if (!m_pictures.isEmpty()) {
            QVERIFY(QDir().mkpath(m_pictures));
            m_pictures = QDir(m_pictures).absolutePath();
        }
        m_animations.install();

        /* noon in summer, the layout for the night would be used otherwise */
        PositionRecord record;
        record.fix = {
            .coord = {48.0970, 11.4993}, .speed = 47, .direction = 20, .valid = true, .timestampSecs = 1718966400};
        m_gui.writeTrack("parked.nmea", {record});
        m_gui.start([this](QJsonObject &config) {
            config["default_layout"] = "Car";
            config["vehicle"] = QJsonArray{
                QJsonObject{
                    {"name", "Local GPS"},
                    {"enabled", true},
                    {"active", 1},
                    {"follow", 1},
                    {"profilename", "car"},
                    {"source", "file:" + m_gui.dir.filePath("parked.nmea")},
                    {"interval", 50},
                    {"on_eof", "stop"}},
                QJsonObject{
                    {"name", "Demo"}, {"enabled", true}, {"profilename", "car"}, {"source", "demo://"}, {"follow", 1}},
            };
        });
        if (QTest::currentTestFailed()) return;
        m_layout = m_gui.layout;
        m_theme = m_gui.engine->singletonInstance<QObject *>("NavitGUI", "Theme");
        QVERIFY(m_theme);
        QGuiApplication::styleHints()->setCursorFlashTime(0);
        QTRY_VERIFY(m_gui.navit->getVehicleState().valid);
        replace("MapNavigationBar", "arrivalTime", "10:42");
        replace("DestinationBar", "arrivalTime", "10:42");
        replace("SpeedGauge", "speed", 47);

        BookmarksStore &places = m_gui.navit->getBookmarks();
        places.addFavourite({"Home, Ringallee 7, 80331 Alphastadt", {48.1000, 11.5000}});
        places.addFavourite({"Work", {48.1010, 11.5010}});
    }

    void init() { reset(); }

    void map() { show("map"); }

    void mapControls() {
        QVERIFY(QMetaObject::invokeMethod(item("MapControls"), "showControls"));
        show("map-controls");
    }

    void menu() {
        QQuickItem *menu = item("MenuDrawer");
        m_layout->setState("menuDrawerOpen");
        show("menu");
        const std::pair<const char *, const char *> pages[] = {
            {"mapRules", "Map Rules"},      {"display", "Display Settings"}, {"layouts", "Layout"},
            {"layers", "Layers"},           {"settings", "Settings"},        {"maps", "Maps"},
            {"vehicleProfiles", "Vehicle"}, {"vehicles", "Position Source"},
        };
        for (const auto &[action, title] : pages) {
            QVERIFY(QMetaObject::invokeMethod(
                menu, "menuItemClicked", QVariant(title), QVariant(action), QVariant(), QVariant(0)));
            show(qPrintable(QString("menu-%1").arg(action)));
            if (QTest::currentTestFailed()) return;
            QVERIFY(QMetaObject::invokeMethod(menu, "close"));
            finishAnimations();
        }
    }

    void placePopup() {
        const QPoint position(300, 100);
        QVERIFY(QMetaObject::invokeMethod(
            m_layout, "openPinpoint", QVariant(position), QVariant(QPoint(0, 0)),
            QVariant("Hauptstraße 12a, 80331 Alphastadt")));
        show("popup");
    }

    void search() {
        QQuickItem *drawer = item("SearchDrawer");
        QObject *controller = searchController();
        QVERIFY(controller);
        auto *addresses = controller->property("addresses").value<QAbstractItemModel *>();
        QVERIFY(addresses);
        m_layout->setState("searchDrawerOpen");
        show("search");

        QQuickItem *tabs = item("TabBar");
        QVERIFY(tabs);
        tabs->setProperty("currentIndex", 1);
        show("search-favourites");
        tabs->setProperty("currentIndex", 0);

        click(GuiFixture::findItems(drawer, "TextField").value(0));
        QCOMPARE(m_layout->state(), "searchDrawerSearchActive");
        const std::pair<const char *, const char *> steps[] = {
            {"country", "Ger"}, {"town", "Al"}, {"street", "Ha"}, {"house", "1"}};
        addresses->setProperty("currentSearchType", 0);
        for (const auto &[step, text] : steps) {
            addresses->setProperty("searchQuery", text);
            const int name = addresses->roleNames().key("name");
            QTRY_VERIFY(
                addresses->rowCount() > 0 && addresses->data(addresses->index(0, 0), name).toString().startsWith(text));
            show(qPrintable(QString("search-%1").arg(step)));
            if (QTest::currentTestFailed()) return;
            if (qstrcmp(step, "house") != 0) QVERIFY(QMetaObject::invokeMethod(addresses, "select", Q_ARG(int, 0)));
        }
        for (QObject *object : drawer->findChildren<QObject *>()) {
            if (object->inherits("QQuickMenu")) {
                QVERIFY(QMetaObject::invokeMethod(object, "popup", Q_ARG(QPointF, QPointF(0, 0))));
                break;
            }
        }
        show("search-menu");
    }

    void pointsOfInterest() {
        QAbstractItemModel *pois = searchController()->property("pois").value<QAbstractItemModel *>();
        m_layout->setState("searchDrawerSearchActive");
        QVERIFY(QMetaObject::invokeMethod(item("SearchDrawer"), "searchPOIs", QVariant("")));
        QTRY_VERIFY(pois->rowCount() > 0);
        show("pois");
    }

    void route() {
        struct pcoord end = GuiFixture::place(48.1030, 11.5031);
        m_gui.navit->set_destination(&end, "Hauptstraße 12a, 80331 Alphastadt", 1);
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        QTRY_VERIFY(!item("DestinationBar")->property("distanceLeft").toString().isEmpty());
        show("route");

        m_layout->setState("routeOverviewPOIs");
        QVERIFY(QMetaObject::invokeMethod(item("SearchDrawer"), "searchPOIs", QVariant("")));
        show("route-pois");
        QVERIFY(QMetaObject::invokeMethod(item("SearchDrawer"), "close"));

        m_layout->setState("routeOverview");
        QVERIFY(QMetaObject::invokeMethod(item("DestinationBar"), "startButtonClicked"));
        QTRY_VERIFY(item("Instructions")->property("visible").toBool());
        replace("SpeedGauge", "speedLimit", 50);
        show("navigation");
        replace("SpeedGauge", "speed", 63);
        QVERIFY(QMetaObject::invokeMethod(item("MapControls"), "showControls"));
        show("navigation-controls");

        m_gui.navit->set_destination(nullptr, nullptr, 0);
        QTRY_VERIFY(m_gui.navit->get_route()->result().segments.empty());
    }

    void calculatingRoute() {
        QQuickItem *text = findText("Calculating Route...");
        QVERIFY(text);
        text->parentItem()->setProperty("visible", true);
        show("calculating");
    }

    void hasNoWarnings() { QVERIFY2(m_gui.warnings.isEmpty(), qPrintable(m_gui.warnings.join('\n'))); }

    void cleanupTestCase() { m_gui.stop(); }
};

int main(int argc, char **argv) {
    GuiFixture::prepareEnvironment();
    QGuiApplication app(argc, argv);
    GuiFixture::prepareApplication(app);
    TestScreens test;
    return QTest::qExec(&test, argc, argv);
}

#include "testScreens.moc"
