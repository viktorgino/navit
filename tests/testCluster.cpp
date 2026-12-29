/**
 * @file
 * @brief The small view of the guidance for a second screen: what it shows in all sizes, and when it is there
 */

#include <QGuiApplication>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QQmlComponent>
#include <QQmlProperty>
#include <QScopeGuard>
#include <QScreen>
#include <QSignalSpy>
#include <algorithm>
#include <cmath>

#include "core/core_thread.h"
#include "core/logging.h"
#include "core/translations.h"
#include "graphics/gui/clusterscreen.h"
#include "graphics/gui/navigationstate.h"
#include "gui_fixture.h"
#include "lane_text.h"
#include "test_parts.h"
#ifdef NAVIT_TEST_SCREENS
#include <qpa/qplatformnativeinterface.h>
#endif

class TestCluster : public QObject {
    Q_OBJECT

    struct Display {
        QSize size;
        double density; /**< Pixels per millimetre */
        double margin;
    };
    static constexpr Display displays[] = {
        {{1280, 480}, 4.4, 0},    /* 12 inches */
        {{800, 480}, 5.2, 0},     /* 7 inches */
        {{480, 480}, 6.7, 0.147}, /* round, 2.8 inches */
        {{480, 480}, 4.8, 0},     /* 4 inches */
        {{1920, 720}, 6.6, 0},    /* 12.3 inches */
        {{480, 800}, 5.2, 0},
    };

    GuiFixture m_gui;
    QString m_pictures; /**< The folder for them, empty to save none */

    ClusterScreen *cluster() const { return m_gui.window->findChild<ClusterScreen *>(); }
    QObject *theme() const { return m_gui.engine->singletonInstance<QObject *>("NavitGUI", "Theme"); }
    static QString text(const QQuickItem *view, const char *name) {
        const auto *item = view ? view->findChild<QQuickItem *>(name) : nullptr;
        return item && item->isVisible() ? item->property("text").toString() : QString();
    }
    static QQuickItem *part(const QObject *view, const char *name) { return view->findChild<QQuickItem *>(name); }

    static QStringList &messages() {
        static QStringList ret;
        return ret;
    }

    /** What is visible has to be complete, and no text may be on another one */
    static void collect(QQuickItem *item, QList<QQuickItem *> &texts) {
        if (!item->isVisible() || item->opacity() == 0) return;
        const bool is_text = item->inherits("QQuickText") && !item->property("text").toString().isEmpty();
        const bool is_icon = item->inherits("Icon") && !item->property("source").toUrl().isEmpty();
        if (is_text || is_icon) texts << item;
        for (QQuickItem *child : item->childItems()) collect(child, texts);
    }
    /** Where the letters are, an item can be wider */
    static QRectF inkOf(const QQuickItem *item) {
        QRectF ret(QPointF(), item->size());
        if (item->inherits("QQuickText")) {
            const double width = std::min(item->property("contentWidth").toDouble(), item->width());
            const int align = item->property("effectiveHorizontalAlignment").toInt();
            if (align == Qt::AlignHCenter) ret.setLeft((item->width() - width) / 2);
            if (align == Qt::AlignRight) ret.setLeft(item->width() - width);
            ret.setWidth(width);
        }
        return item->mapRectToScene(ret);
    }

   private slots:
    void initTestCase() {
        m_pictures = qEnvironmentVariable("NAVIT_TEST_SCREENSHOTS");
#ifdef NAVIT_TEST_LOCALE_DIR
        /* one that has no texts yet, but another direction */
        const QString language = qEnvironmentVariable("NAVIT_TEST_LANGUAGE", "C");
        QCOMPARE(Translations::load(language, NAVIT_TEST_LOCALE_DIR), language != "C");
        QCOMPARE(Translations::isRightToLeft(), language != "C");
#endif
        m_gui.start([this](QJsonObject &config) {
            m_gui.addRoads(config);
            /* only the labels have names */
            QFile roads(m_gui.dir.filePath("roads.txt"));
            QVERIFY(roads.open(QIODevice::ReadWrite));
            QByteArray content = roads.readAll();
            content.replace("label=", "street_name=");
            QVERIFY(roads.resize(0) && roads.seek(0));
            roads.write(content);
        });
        if (QTest::currentTestFailed()) return;
        QVERIFY(cluster());
        static QtMessageHandler before = nullptr;
        before = qInstallMessageHandler([](QtMsgType type, const QMessageLogContext &context, const QString &message) {
            if (message.contains("cluster")) messages() << message;
            before(type, context, message);
        });
    }

    void init() {
        messages().clear();
        QVERIFY(m_gui.setVehicle("Village"));
        QTRY_VERIFY(m_gui.navit->getVehicleState().valid);
    }

    void cleanup() {
        cluster()->setSettings({});
        m_gui.navit->set_destination(nullptr, nullptr, 0);
        m_gui.layout->setState("");
        QTRY_COMPARE(m_gui.destinationCount(), 0);
    }

    /** Nobody gets it without asking for it */
    void isOffByDefault() {
        QVERIFY(!cluster()->isSeparate() && !cluster()->isSplit());
        QVERIFY(!cluster()->window());
        QCOMPARE(m_gui.layout->width(), m_gui.window->width());
    }

    void sizes_data() {
        QTest::addColumn<QVariantMap>("state");
        QTest::addColumn<QVariantMap>("speed");
        QTest::addColumn<QVariantMap>("alert");
        QTest::addColumn<bool>("guiding");
        const QUrl left = QUrl::fromLocalFile(QDir(NAVIT_TEST_ICONS_DIR).filePath("nav_left_2_bk.svg"));
        const QUrl right = QUrl::fromLocalFile(QDir(NAVIT_TEST_ICONS_DIR).filePath("nav_right_1_bk.svg"));
        const QUrl roundabout = QUrl::fromLocalFile(QDir(NAVIT_TEST_ICONS_DIR).filePath("nav_roundabout_l3_bk.svg"));
        const auto lanes = [](const char *names) {
            const Lanes all = LaneText::lanes(names);
            return NavigationState::describe(all, {.first = 0, .count = all.size()});
        };
        const QVariantMap route{
            {"status", NavigationState::Navigating},
            {"nextTurn", "Bute Street"},
            {"nextTurnBesideSign", "Bute Street"},
            {"nextTurnDistance", "350 m"},
            {"nextTurnIcon", left},
            {"arrivalTime", "17:42"},
            {"distance", "105 km"},
            {"currentStreet", "Lloyd George Avenue"},
        };
        const auto with = [](QVariantMap map, const QVariantMap &other) {
            map.insert(other);
            return map;
        };
        const QVariantMap slow{{"speed", 47}, {"limit", 50}, {"unit", "km/h"}};
        const QVariantMap fast{{"speed", 137}, {"limit", 120}, {"unit", "km/h"}, {"tooFast", true}};
        const QVariantMap camera{{"active", true}, {"image", "camera"}, {"distance", "300 m"}, {"limit", 70}};
        const Signpost board{
            .exit = "33",
            .roads = {{"A4232", RoadClass::Trunk}},
            .places = {"Cardiff West", "Barry", "Penarth"},
            .road = RoadClass::Motorway,
            .country = 826};
        const QVariantMap sign{{"sign", NavigationState::describe(board, true)}, {"nextTurnBesideSign", ""}};
        const QString long_name = "Llanfairpwllgwyngyllgogerychwyrndrobwllllantysiliogogogoch Road (A5025)";

        QTest::newRow("route") << route << slow << QVariantMap() << true;
        QTest::newRow("lanes") << with(route, {{"lanes", lanes("*L|*L;T|T|T|R")}}) << slow << QVariantMap() << true;
        QTest::newRow("then") << with(route, {{"thenIcon", right}, {"nextTurnIcon", roundabout}}) << slow
                              << QVariantMap() << true;
        QTest::newRow("sign") << with(route, sign) << slow << QVariantMap() << true;
        QTest::newRow("everything") << with(
                                           with(route, sign), {{"lanes", lanes("*sl|?sl|T|T|T|T|T|T")},
                                                               {"lanesRight", 2},
                                                               {"thenIcon", right},
                                                               {"positionEstimated", true},
                                                               {"nextTurnDistance", "1000 yd"}})
                                    << fast << camera << true;
        QTest::newRow("long-name") << with(route, {{"nextTurn", long_name}, {"nextTurnBesideSign", long_name}}) << fast
                                   << QVariantMap() << true;
        QTest::newRow("mph")
            << with(route, {{"nextTurnDistance", "0.4 mi"}, {"distance", "1250 mi"}, {"arrivalTime", "11:42 PM"}})
            << QVariantMap{{"speed", 104}, {"limit", 70}, {"unit", "mph"}, {"tooFast", true}}
            << QVariantMap{{"active", true}, {"image", "school"}} << true;
        /* no trip, also while the driver looks at the route to a place */
        QTest::newRow("street") << route << slow << camera << false;
        QTest::newRow("long-street") << QVariantMap{{"currentStreet", long_name}} << slow << QVariantMap() << false;
        QTest::newRow("no-street") << QVariantMap() << slow << QVariantMap() << false;
        QTest::newRow("no-position") << QVariantMap{{"positionKnown", false}} << slow << QVariantMap() << false;
        QTest::newRow("lost") << with(
                                     route,
                                     {{"routeLost", true},
                                      {"routeError", "There is no street for this vehicle near the destination"}})
                              << slow << QVariantMap() << true;
    }
    /** Everything is there and can be read, whatever the size of the screen is */
    void sizes() {
        QFETCH(QVariantMap, state);
        QFETCH(QVariantMap, speed);
        QFETCH(QVariantMap, alert);
        QFETCH(bool, guiding);
        QQmlComponent component(m_gui.engine.get());
        component.setData(
            R"(import NavitGUI
import QtQuick
Window {
    id: root
    width: 640
    height: 400
    visible: true
    property alias view: view
    property alias shownState: fakeState
    property alias shownSpeed: fakeSpeed
    property alias shownAlert: fakeAlert
    QtObject {
        id: fakeState
        property int status: NavigationState.Idle
        property bool positionKnown: true
        property bool positionEstimated: false
        property bool routeLost: false
        property string routeError: ""
        property string lineHint: ""
        property string nextTurn: ""
        property string nextTurnBesideSign: ""
        property string nextTurnDistance: ""
        property url nextTurnIcon: ""
        property url thenIcon: ""
        property var sign: ({})
        property var lanes: []
        property int lanesLeft: 0
        property int lanesRight: 0
        property string arrivalTime: ""
        property string distance: ""
        property string currentStreet: ""
    }
    QtObject {
        id: fakeSpeed
        property int speed: 0
        property bool speedKnown: true
        property int limit: -1
        property bool tooFast: false
        property string unit: ""
    }
    QtObject {
        id: fakeAlert
        property bool active: false
        property string image: ""
        property string distance: ""
        property int limit: 0
    }
    ClusterView { id: view; anchors.fill: parent; navigation: fakeState; speed: fakeSpeed; alert: fakeAlert }
})",
            QUrl("test"));
        const std::unique_ptr<QObject> object(component.create());
        auto *window = qobject_cast<QQuickWindow *>(object.get());
        QVERIFY2(window, qPrintable(component.errorString()));
        auto *view = object->property("view").value<QQuickItem *>();
        const auto set = [&](const char *name, const QVariantMap &values) {
            auto *target = object->property(name).value<QObject *>();
            for (auto i = values.begin(); i != values.end(); ++i)
                QVERIFY2(target->setProperty(i.key().toUtf8(), i.value()), qPrintable(i.key()));
        };
        set("shownState", state);
        set("shownSpeed", speed);
        set("shownAlert", alert);
        view->setProperty("guiding", guiding);
        const auto day = qScopeGuard([this] { m_gui.navit->set_layout_by_name("Car"); });

        const bool lost = state["routeLost"].toBool(), known = state.value("positionKnown", true).toBool();
        for (const Display &display : displays) {
            view->setProperty("density", display.density);
            view->setProperty("margin", display.margin);
            window->resize(display.size);
            QTRY_COMPARE(view->size().toSize(), display.size);
            for (const char *layout : {"Car", "Car-dark"}) {
                m_gui.navit->set_layout_by_name(layout);
                const bool is_night = QByteArray(layout) == "Car-dark";
                QVariantMap icons;
                for (const char *icon : {"nextTurnIcon", "thenIcon"}) {
                    if (state.contains(icon))
                        icons[icon] = QUrl(state[icon].toUrl().toString().replace("_bk", is_night ? "_wh" : "_bk"));
                }
                set("shownState", icons);
                QTRY_COMPARE(theme()->property("night").toReal(), is_night ? 1. : 0.);
                const QByteArray name = QByteArray(QTest::currentDataTag()) + "-" +
                                        QByteArray::number(display.size.width()) + "x" +
                                        QByteArray::number(display.size.height()) +
                                        (display.margin > 0 ? "-round" : "") + (is_night ? "-night" : "-day");
                /* the picture is made for the new size, and the places of all items with it */
                QImage picture;
                QTRY_COMPARE((picture = window->grabWindow()).size(), display.size);
                picture = window->grabWindow();
                if (!m_pictures.isEmpty()) QVERIFY(picture.save(m_pictures + "/cluster-" + name + ".png"));

                QList<QQuickItem *> shown;
                collect(view, shown);
                const double edge = display.margin * std::min(display.size.width(), display.size.height());
                const QRectF area = QRectF(QPointF(), display.size).adjusted(edge, edge, -edge, -edge);
                const double smallest = std::min(3.4 * display.density, area.height() * 0.05);
                for (const QQuickItem *item : std::as_const(shown)) {
                    const QByteArray what = name + ' ' + item->objectName().toUtf8() + ' ' +
                                            item->property("text").toString().toUtf8() + ' ' +
                                            item->property("source").toUrl().fileName().toUtf8();
                    QVERIFY2(area.adjusted(-1, -1, 1, 1).contains(inkOf(item)), what);
                    if (item->inherits("QQuickText")) {
                        const QFont font = item->property("font").value<QFont>();
                        /* the unit, and the limit on the sign of a camera is also beside the speed */
                        const bool is_extra = item->property("text").toString() == speed["unit"].toString() ||
                                              item->parentItem()->objectName() == "alertLimit";
                        QVERIFY2(
                            font.pixelSize() >= smallest * (is_extra ? 0.6 : 1),
                            what + QByteArray::number(font.pixelSize()));
                        const bool may_be_cut = item->property("text").toString().size() > 50;
                        QVERIFY2(may_be_cut || !item->property("truncated").toBool(), what);
                    }
                    else {
                        QVERIFY2(item->height() >= smallest, what);
                    }
                    for (const QQuickItem *other : std::as_const(shown)) {
                        /* several arrows can be on a lane, and the limit is on the sign of the camera */
                        if (other <= item || other->parentItem() == item->parentItem() || item->isAncestorOf(other) ||
                            other->isAncestorOf(item))
                            continue;
                        const QRectF both = inkOf(item) & inkOf(other);
                        QVERIFY2(
                            both.width() < 2 || both.height() < 2, what + " covers " +
                                                                       other->property("text").toString().toUtf8() +
                                                                       other->objectName().toUtf8());
                    }
                }
                const bool on_route = guiding && !lost && known;
                QCOMPARE(part(view, "clusterArrow")->isVisible(), on_route);
                QCOMPARE(text(view, "clusterDistance"), on_route ? state["nextTurnDistance"].toString() : QString());
                /* the alert can need the place */
                if (!on_route || alert.isEmpty()) QCOMPARE(part(view, "clusterArrival")->isVisible(), on_route);
                const bool has_lanes = !state["lanes"].toList().isEmpty(), has_then = state.contains("thenIcon");
                QCOMPARE(part(view, "clusterLanes")->isVisible(), has_lanes);
                /* only the smallest one doesn't have the space for all */
                if (!has_lanes || !has_then || display.margin == 0)
                    QVERIFY2(part(view, "clusterThen")->isVisible() == has_then, name);
                QCOMPARE(part(view, "clusterAlert")->isVisible(), !alert.isEmpty());
                if (!on_route && known) QCOMPARE(text(view, "clusterStreet"), state["currentStreet"].toString());
                if (lost) QCOMPARE(text(view, "clusterNotice"), state["routeError"].toString());
                if (!known) QVERIFY(!text(view, "clusterNotice").isEmpty());
                const auto *gauge = GuiFixture::findItems(view, "SpeedGauge").value(0);
                QVERIFY(gauge && gauge->property("speedKnown").toBool() == known);
                /* an alert has a background */
                if (!alert.isEmpty()) {
                    const QRectF both = GuiFixture::rect(gauge) & GuiFixture::rect(part(view, "clusterAlert"));
                    QVERIFY2(both.width() < 2 || both.height() < 2, name + ": the alert covers the speed");
                }
            }
        }
    }

    /** A window of its own beside the one with the map, during a trip */
    void ownWindow() {
        cluster()->setSettings({.show = "window", .screen = {}, .width = 640, .height = 400});
        QTRY_VERIFY(cluster()->window() && cluster()->window()->isVisible());
        QQuickWindow *window = cluster()->window();
        QCOMPARE(window->size(), QSize(640, 400));
        QVERIFY(window->flags().testFlag(Qt::WindowDoesNotAcceptFocus));
        QVERIFY(!window->transientParent());
        const auto *view = part(window, "clusterView");
        QVERIFY(view);
        QTRY_COMPARE(text(view, "clusterStreet"), "West Village");
        QVERIFY(!part(view, "clusterArrow")->isVisible());

        /* only the route to a place */
        struct pcoord place = GuiFixture::place(51.5, 2.105);
        m_gui.navit->set_destination(&place, "East Village", 0);
        auto *state = m_gui.layout->findChild<NavigationState *>();
        QTRY_COMPARE(state->status(), NavigationState::Navigating);
        QTRY_VERIFY(!state->nextTurnDistance().isEmpty());
        QVERIFY(!part(view, "clusterArrow")->isVisible());
        m_gui.navit->startTrip();
        QTRY_VERIFY(part(view, "clusterArrow")->isVisible());
        QCOMPARE(text(view, "clusterDistance"), state->nextTurnDistance());
        QVERIFY(part(view, "clusterArrival")->isVisible());

        /* the map isn't needed for it */
        m_gui.window->showMinimized();
        QVERIFY(window->isVisible());
        m_gui.window->showNormal();
        m_gui.window->resize(800, 480);

        /* the trip ends */
        m_gui.navit->set_destination(nullptr, nullptr, 0);
        QTRY_VERIFY(!part(view, "clusterArrow")->isVisible());
        QTRY_COMPARE(text(view, "clusterStreet"), "West Village");
    }

    /** It would warm up the car otherwise */
    void drawsNothingWithoutAChange() {
        cluster()->setSettings({.show = "window", .screen = {}, .width = 640, .height = 400});
        QTRY_VERIFY(cluster()->window() && cluster()->window()->isVisible());
        QQuickWindow *window = cluster()->window();
        QTRY_COMPARE(text(part(window, "clusterView"), "clusterStreet"), "West Village");
        QCoreApplication::processEvents();
        window->grabWindow();
        QTest::qWait(300);
        QSignalSpy drawn(window, &QQuickWindow::afterRendering);
        /* the vehicle stands, and there is a position each second */
        for (int i = 0; i < 5; i++) {
            CoreThread::run([this] { emit m_gui.navit->getSignals().vehicleMoved(); }, true);
            QTest::qWait(50);
        }
        QCOMPARE(drawn.size(), 0);
        /* and it isn't that nothing is ever counted */
        m_gui.navit->set_layout_by_name("Car-dark");
        QTRY_VERIFY(!drawn.isEmpty());
        m_gui.navit->set_layout_by_name("Car");
        QTRY_COMPARE(theme()->property("night").toReal(), 0.);
    }

    /** Navit goes on without it, and it doesn't come back by itself */
    void isClosedByTheUser() {
        cluster()->setSettings({.show = "window"});
        QTRY_VERIFY(cluster()->window() && cluster()->window()->isVisible());
        cluster()->window()->close();
        QCoreApplication::processEvents();
        QVERIFY(!cluster()->window()->isVisible() && m_gui.window->isVisible());

        /* the other way round nothing is left, so that Navit ends */
        cluster()->setSettings({.show = "window"});
        QTRY_VERIFY(cluster()->window() && cluster()->window()->isVisible());
        m_gui.window->close();
        const bool is_visible = cluster()->window()->isVisible();
        m_gui.window->show();
        QVERIFY(!is_visible);
    }

    /** The map is beside it */
    void split() {
        const auto usual = qScopeGuard([this] { m_gui.window->resize(800, 480); });
        cluster()->setSettings({.show = "split", .width = 700});
        for (const QString side : {"left", "right"}) {
            cluster()->setSettings({.show = "split", .width = 700, .side = side});
            m_gui.window->resize(1920, 720);
            QTRY_COMPARE(m_gui.layout->width(), 1220);
            const auto *view = part(m_gui.window, "clusterView");
            QVERIFY(view && view->isVisible());
            QCOMPARE(view->size(), QSizeF(700, 720));
            QVERIFY(!GuiFixture::rect(view).intersects(GuiFixture::rect(m_gui.layout)));
            QCOMPARE(GuiFixture::rect(view).x(), side == "left" ? 0 : 1220);
            /* the buttons that wait beside the map can't be touched here */
            m_gui.window->grabWindow();
            for (int y = 5; y < 720; y += 10) {
                for (int x = 5; x < 700; x += 10) {
                    const QPointF point(GuiFixture::rect(view).x() + x, y);
                    QVERIFY(!GuiFixture::touchedAt(m_gui.window->contentItem(), point));
                }
            }
            /* not more than half of it */
            m_gui.window->resize(1200, 480);
            QTRY_COMPARE(m_gui.layout->width(), 600);
            /* there is no space beside the map */
            m_gui.window->resize(480, 800);
            QTRY_COMPARE(m_gui.layout->width(), 480);
            QVERIFY(!part(m_gui.window, "clusterView"));
        }
        QVERIFY(!cluster()->window());
    }

    void screenNames() {
        const QList<QScreen *> screens = QGuiApplication::screens();
        QCOMPARE(ClusterScreen::find(screens, "1"), screens.first());
        for (const char *wrong : {"0", "-1", "9", "", "no such screen"})
            QCOMPARE(ClusterScreen::find(screens, wrong), nullptr);
    }

    /** Navit works like without it, and tells why */
    void screenIsMissing() {
        cluster()->setSettings({.show = "screen", .screen = "2"});
        QTRY_VERIFY(cluster()->window());
        QVERIFY(!cluster()->window()->isVisible());
        QCOMPARE(messages().size(), 1);
        QVERIFY2(messages().first().contains("\"2\""), qPrintable(messages().first()));
        /* and it doesn't cover the map */
        messages().clear();
        cluster()->setSettings({.show = "screen", .screen = "1"});
        QTRY_VERIFY(cluster()->window());
        QVERIFY(!cluster()->window()->isVisible());
        QCOMPARE(messages().size(), 1);
    }

#ifdef NAVIT_TEST_SCREENS
    /** The screens of the platform without a screen */
    static void setScreens(const QStringList &names) {
        QPlatformNativeInterface *platform = QGuiApplication::platformNativeInterface();
        QJsonArray screens;
        for (const QString &name : names) {
            const int number = name.isEmpty() ? 0 : name.back().digitValue();
            screens.append(
                QJsonObject{{"name", name}, {"x", 1000 * number}, {"y", 0}, {"width", 900}, {"height", 600}});
        }
        const auto change = reinterpret_cast<void (*)(QJsonObject, QPlatformNativeInterface *)>(
            platform->nativeResourceForIntegration("setConfiguration"));
        QVERIFY(change);
        change({{"screens", screens}}, platform);
        QCoreApplication::processEvents();
    }

    /** It goes and comes with its screen, and never takes the one of the map */
    void screenIsUnplugged_data() {
        QTest::addColumn<QString>("name");
        QTest::newRow("by its name") << "wheel 2";
        /* the number changes while another one is switched off */
        QTest::newRow("by its number") << "2";
    }
    void screenIsUnplugged() {
        QFETCH(QString, name);
        /* the first one has no name, and there must always be one */
        setScreens({"", "Map 1"});
        setScreens({"Map 1"});
        const auto usual = qScopeGuard([] { setScreens({"Map 1"}); });
        QTRY_COMPARE(m_gui.window->screen()->name(), "Map 1");
        cluster()->setSettings({.show = "screen", .screen = name});
        QTRY_VERIFY(cluster()->window());
        QQuickWindow *window = cluster()->window();
        QVERIFY(!window->isVisible());
        for (int i = 0; i < 3; i++) {
            setScreens({"Map 1", "Wheel 2"});
            QTRY_VERIFY(window->isVisible());
            QCOMPARE(window->screen()->name(), "Wheel 2");
            QCOMPARE(window->geometry(), window->screen()->geometry());
            QCOMPARE(m_gui.window->screen()->name(), "Map 1");
            bool was_on_the_map = false;
            const auto watch =
                connect(window, &QWindow::screenChanged, this, [&] { was_on_the_map |= window->isVisible(); });
            setScreens({"Map 1"});
            QVERIFY(!window->isVisible());
            QTest::qWait(50);
            QVERIFY(!window->isVisible() && !was_on_the_map);
            disconnect(watch);
        }
        messages().removeIf([](const QString &message) { return !message.contains("isn't shown"); });
        QCOMPARE(messages().size(), 1);

        /* The screen with the map is switched off: the driver still has the instructions */
        setScreens({"Map 1", "Wheel 2"});
        QTRY_VERIFY(window->isVisible());
        for (int i = 0; i < 2; i++) {
            setScreens({"Wheel 2"});
            QTRY_COMPARE(m_gui.window->screen()->name(), "Wheel 2");
            QTest::qWait(300);
            QVERIFY(window->isVisible());
            QCOMPARE(window->screen()->name(), "Wheel 2");
            /* and the map goes back, nobody could see it there */
            setScreens({"Map 1", "Wheel 2"});
            QTRY_COMPARE(m_gui.window->screen()->name(), "Map 1");
            QVERIFY(m_gui.window->screen()->geometry().contains(m_gui.window->geometry()));
            QTest::qWait(300);
            QVERIFY(window->isVisible());
            QCOMPARE(window->screen()->name(), "Wheel 2");
        }

        /* another one that was already there isn't taken instead, but a new one is */
        setScreens({"Map 1"}); /* the ones that come back are the last ones */
        setScreens({"Map 1", "Wheel 2"});
        setScreens({"Map 1", "Wheel 2", "Rear 3"});
        cluster()->setSettings({.show = "screen", .screen = "2"});
        QTRY_COMPARE(window->screen()->name(), "Wheel 2");
        setScreens({"Map 1", "Rear 3"});
        QTest::qWait(300);
        QVERIFY(!window->isVisible());
        setScreens({"Map 1"});
        setScreens({"Map 1", "New 4"});
        QTRY_VERIFY(window->isVisible());
        QCOMPARE(window->screen()->name(), "New 4");
    }

    /** The user moves the map there, or it was there the last time */
    void mapIsOnTheSameScreen() {
        setScreens({"", "Map 1"});
        setScreens({"Map 1"});
        const auto usual = qScopeGuard([] { setScreens({"Map 1"}); });
        setScreens({"Map 1", "Wheel 2"});
        QTRY_COMPARE(m_gui.window->screen()->name(), "Map 1");
        cluster()->setSettings({.show = "screen", .screen = "2"});
        QTRY_VERIFY(cluster()->window() && cluster()->window()->isVisible());
        const QQuickWindow *window = cluster()->window();
        QTest::qWait(300); /* the map was on another screen before */
        QTRY_VERIFY(!cluster()->isStarting());
        messages().clear();
        /* It can still have the place that it had on a screen that is gone. That one is on none of these, and the
         * window wouldn't come back from the other screen with it. */
        const QPoint before(1020, 30);
        m_gui.window->setPosition(before);
        QTRY_COMPARE(m_gui.window->position(), before);
        QCOMPARE(m_gui.window->screen()->name(), "Map 1");
        m_gui.window->setPosition(2010, 20);
        QTRY_COMPARE_WITH_TIMEOUT(m_gui.window->screen()->name(), "Wheel 2", 20000);
        QTRY_VERIFY(!window->isVisible());
        QCOMPARE(messages().filter("already has the map").size(), 1);
        m_gui.window->setPosition(before);
        QTRY_COMPARE(m_gui.window->screen()->name(), "Map 1");
        QTRY_VERIFY(window->isVisible());
        QCOMPARE(window->screen()->name(), "Wheel 2");

        /* at the start the main window is moved to its last place after everything was created, sometimes late */
        for (const int delay : {0, 400}) {
            m_gui.window->hide();
            cluster()->setMainWindow(nullptr);
            cluster()->setSettings({.show = "screen", .screen = "2"});
            cluster()->setMainWindow(m_gui.window);
            QStringList maps; /* where the map is when this gets visible */
            const auto watch = connect(window, &QWindow::visibleChanged, this, [&](bool visible) {
                if (visible) maps << m_gui.window->screen()->name();
            });
            m_gui.window->show();
            QTest::qWait(delay);
            bool was_there = false;
            const auto watch_map = connect(m_gui.window, &QWindow::screenChanged, this, [&](const QScreen *screen) {
                was_there |= screen && screen->name() == "Wheel 2";
            });
            m_gui.window->setPosition(2010, 20);
            QTRY_VERIFY(was_there && window->isVisible() && m_gui.window->screen()->name() == "Map 1");
            disconnect(watch_map);
            QTest::qWait(300);
            disconnect(watch);
            QVERIFY(window->isVisible());
            maps.removeDuplicates();
            QCOMPARE(maps, QStringList("Map 1"));
            QCOMPARE(window->screen()->name(), "Wheel 2");
            QCOMPARE(m_gui.window->screen()->name(), "Map 1");
            QCOMPARE(m_gui.window->size(), QSize(800, 480));
        }
    }
#endif

    void cleanupTestCase() {
        qInstallMessageHandler(nullptr);
        m_gui.stop();
        QVERIFY2(m_gui.warnings.isEmpty(), qPrintable(m_gui.warnings.join('\n')));
    }
};

int main(int argc, char *argv[]) {
    GuiFixture::prepareEnvironment();
    QGuiApplication app(argc, argv);
    GuiFixture::prepareApplication(app);
    TestCluster test;
    return run_test_part(test);
}

#include "testCluster.moc"
