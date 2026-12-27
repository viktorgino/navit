#include <algorithm>

#include "core/core_thread.h"
#include "core/router.h"
#include "graphics/gui/navigationstate.h"
#include "graphics/gui/routecontroller.h"
#include "gui_fixture.h"
#include "package_folder.h"

/** The whole program drives over the junctions in data/routing/signs.osm: what the map knows gets to the screen */
class TestJunctionDrive : public QObject {
    Q_OBJECT

    GuiFixture m_gui;
    NavigationState *m_state = nullptr;

    QQuickItem *item(const char *type) const { return m_gui.findItem(type); }

    /** The core and the interface have used everything until now, and all has its place */
    void finish() {
        CoreThread::run([] {}, true);
        QCoreApplication::processEvents();
        m_gui.window->grabWindow();
    }
    void drive(double lat, double lng) {
        struct pcoord place = GuiFixture::place(lat, lng);
        m_gui.navit->set_position(&place);
        finish();
    }
    void start(double lat, double lng) {
        struct pcoord place = GuiFixture::place(lat, lng);
        m_gui.navit->set_destination(&place, "End", 1);
        const auto isThere = [this] {
            RouteState state;
            CoreThread::run([&] { state = m_gui.navit->get_route()->state(); }, true);
            return state.status == RouteStatus::Done && state.route->waypoints.front().description == "End";
        };
        QTRY_VERIFY_WITH_TIMEOUT(isThere(), 60000);
        m_gui.clickSettled([this] { return m_gui.findButton("Start"); }, "Start");
        QTRY_COMPARE(m_gui.layout->state(), "");
        /* the button for the way back to the vehicle needs the place of the sign until it has moved away */
        const QQuickItem *button = m_gui.findButton("md-locate.svg");
        QVERIFY(button);
        QTRY_VERIFY(button->x() >= m_gui.layout->width());
        finish();
    }
    QStringList advice() const {
        QStringList ret;
        for (const QVariant &lane : item("LaneBar")->property("lanes").toList())
            ret << lane.toMap()["advice"].toString();
        return ret;
    }
    QString instruction() const { return item("Instructions")->property("street").toString(); }

   private slots:
    void initTestCase() {
        PackageFolder signs("xx-three", "Signs");
        signs.routing = PackageFolder::dataOf("signs.tar");
        signs.set(
            "area",
            PackageFolder::area({{-29.95, 45.48}, {-29.88, 45.48}, {-29.88, 45.51}, {-29.95, 45.51}, {-29.95, 45.48}}));
        signs.describeFiles();
        const QString folder = m_gui.dir.filePath("signs");
        QVERIFY(signs.write(folder));
        m_gui.start([&](QJsonObject &config) {
            const QJsonArray maps{QJsonObject{{"type", "package"}, {"data", folder}}};
            config["mapsets"] = QJsonArray{QJsonObject{{"maps", maps}}};
            config["vehicle"] = QJsonArray{};
        });
        if (QTest::currentTestFailed()) return;
        m_state = m_gui.layout->findChild<NavigationState *>();
        QVERIFY(m_state && item("JunctionInfo") && item("RoadSign") && item("LaneBar") && item("Instructions"));
    }

    void cleanup() {
        m_gui.window->resize(800, 480);
        m_gui.navit->set_destination(nullptr, nullptr, 0);
        QTRY_COMPARE(m_state->status(), NavigationState::Idle);
        finish();
        QVERIFY(m_state->sign().isEmpty() && m_state->lanes().isEmpty() && !m_state->routeHasLanes());
    }

    /** From before exit 12 until behind it */
    void showsTheSignAndTheLanes() {
        const QQuickItem *info = item("JunctionInfo"), *board = item("RoadSign"), *bar = item("LaneBar");
        drive(45.5000, -29.9340);
        start(45.4960, -29.9050);
        if (QTest::currentTestFailed()) return;

        /* 1100 m before it there is only the sign, and the place for the lanes */
        QVERIFY(board->isVisible() && !bar->isVisible());
        const QVariantMap sign = board->property("sign").toMap();
        QCOMPARE(sign["exit"].toString(), "12");
        QCOMPARE(sign["left"].toBool(), false);
        QCOMPARE(sign["places"].toStringList(), QStringList({"Harbour", "Old Town", "Airport"}));
        QCOMPARE(sign["roads"].toList().value(0).toMap()["text"].toString(), "A7");
        QVERIFY(m_state->routeHasLanes() && info->property("hasLanes").toBool());
        const QRectF place = GuiFixture::rect(info), signPlace = GuiFixture::rect(board);

        /* the lanes come, and nothing moves */
        drive(45.5000, -29.9250);
        QVERIFY(board->isVisible() && bar->isVisible());
        QCOMPARE(advice(), QStringList({"wrong", "recommended", "recommended"}));
        const QRectF now = GuiFixture::rect(info), signNow = GuiFixture::rect(board);
        QCOMPARE(std::pair(now.y(), now.height()), std::pair(place.y(), place.height()));
        QCOMPARE(std::pair(signNow.y(), signNow.height()), std::pair(signPlace.y(), signPlace.height()));
        QVERIFY(now.contains(GuiFixture::rect(bar)));

        /* on the slip road, up to the next junction */
        drive(45.49925, -29.9180);
        QVERIFY(!board->isVisible() && !bar->isVisible());
        QVERIFY(info->property("hasLanes").toBool());
        drive(45.4974, -29.9138);
        QCOMPARE(advice(), QStringList({"possible", "recommended", "wrong"}));
    }

    /** The sign makes a part of the text needless, but only as long as it can be seen */
    void textKnowsWhetherTheSignIsThere() {
        drive(45.5000, -29.9340);
        start(45.4960, -29.9050);
        if (QTest::currentTestFailed()) return;
        QVERIFY(item("RoadSign")->isVisible());
        QCOMPARE(instruction(), m_state->nextTurnBesideSign());
        QVERIFY(!instruction().contains("A7"));

        m_gui.window->resize(480, 800);
        QTRY_COMPARE(m_gui.layout->size().toSize(), QSize(480, 800));
        finish();
        QVERIFY(item("RoadSign")->isVisible());
        const struct pcoord place = GuiFixture::place(45.4985, -29.9100);
        QVERIFY(QMetaObject::invokeMethod(
            m_gui.layout, "openPlace", QVariant(QPoint(place.x, place.y)), QVariant("Mill Street")));
        QTRY_VERIFY(item("PlaceSheet")->isVisible());
        finish();
        QVERIFY(!item("RoadSign")->isVisible());
        QCOMPARE(instruction(), "A7");
        QVERIFY(QMetaObject::invokeMethod(m_gui.layout, "closePlace"));
        QTRY_VERIFY(!item("PlaceSheet")->isVisible());
    }

    /** Ten lanes are too many for the screen */
    void tellsWhereLanesAreMissing() {
        drive(45.4930, -29.8860);
        start(45.4922, -29.8850);
        if (QTest::currentTestFailed()) return;
        const QQuickItem *bar = item("LaneBar");
        QVERIFY(bar->isVisible());
        QCOMPARE(advice(), QStringList(8, "recommended"));
        QCOMPARE(bar->property("before").toInt(), 2);
        QCOMPARE(bar->property("after").toInt(), 0);
    }

    void hasNoWarnings() { QVERIFY2(m_gui.warnings.isEmpty(), qPrintable(m_gui.warnings.join('\n'))); }

    void cleanupTestCase() { m_gui.stop(); }
};

int main(int argc, char **argv) {
    GuiFixture::prepareEnvironment();
    QGuiApplication app(argc, argv);
    GuiFixture::prepareApplication(app);
    TestJunctionDrive test;
    return QTest::qExec(&test, argc, argv);
}

#include "testJunctionDrive.moc"
