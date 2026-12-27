#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonObject>
#include <QMutex>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

#include "core/core_thread.h"
#include "core/nmea.h"
#include "core/router.h"
#include "core/street_flags.h"
#include "graphics/gui/navigationstate.h"
#include "graphics/gui/speedstate.h"
#include "gui_fixture.h"

/**
 * The whole program in a tunnel, with a receiver that has no position there
 *
 * With the argument "--off" the same is done with "tunnels" switched off in navit.json.
 */
class TestTunnelGui : public QObject {
    Q_OBJECT

    /** Along the road from west to east, in meters */
    static constexpr double entrance = 150, tunnel_end = 400, road_end = 3000;
    static constexpr double speed = 108; /**< In km/h, 30 m per second */

    /** What the program shows after a position, or without one */
    struct Shown {
        NavitVehicleState state;
        double place; /**< Along the road */
    };

    const bool m_on;
    GuiFixture m_gui;
    Navit *m_navit = nullptr;
    QQuickItem *m_layout = nullptr;

    /* The receiver: another program tells the positions, with the real time */
    QTcpServer m_receiver;
    QTimer m_next;
    QElapsedTimer m_since;
    std::unique_ptr<QTcpSocket> m_reader;

    void send() {
        if (!m_reader) return;
        const double place = 5 + speed / 3.6 * m_since.elapsed() / 1000;
        PositionRecord record;
        record.fix = {
            .coord = at(place),
            .speed = speed,
            .direction = 90,
            .valid = place < entrance || place > tunnel_end,
            .timestampSecs = 1718966400 + m_since.elapsed() / 1000};
        m_reader->write(to_nmea(record));
    }

    static GeoCoord at(double meters) { return {.lat = 51.5, .lng = 2 + meters / 69299}; }
    static double along(const coord_geo &position) { return (position.lng - 2) * 69299; }

    std::shared_ptr<const RouteResult> route() const {
        std::shared_ptr<const RouteResult> ret;
        CoreThread::run([&] { ret = m_navit->get_route()->result(); }, true);
        return ret;
    }
    QQuickItem *findText(QQuickItem *parent, const QString &text) const {
        for (QQuickItem *item : GuiFixture::findItems(parent, "QQuickText")) {
            if (item->isVisible() && item->property("text").toString() == text) return item;
        }
        return nullptr;
    }
    QQuickItem *notice() const { return findText(m_gui.findItem("StreetLabel"), "Estimated position"); }

    /** Begin a trip, and drive as soon as there is a route */
    void drive(double destination) {
        QVERIFY(m_navit->setVehicle("Parked"));
        QTRY_VERIFY(m_navit->getVehicleState().valid && m_navit->getVehicleState().speed < 1);
        const GeoCoord place = at(destination);
        struct pcoord point = GuiFixture::place(place.lat, place.lng);
        m_navit->set_destination(&point, "Destination", 1);
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        QTRY_COMPARE(route()->status, RouteStatus::Done);
        QVERIFY(QMetaObject::invokeMethod(m_gui.findItem("RoutePreview"), "started"));
        QTRY_COMPARE(m_layout->state(), "");
        QVERIFY(m_navit->setVehicle("Drive"));
    }

   public:
    explicit TestTunnelGui(bool on) : m_on(on) {}

   private slots:
    void initTestCase() {
        QFile file(m_gui.dir.filePath("tunnel.txt"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        const auto add = [&](const char *name, int flags, double from, double to) {
            const GeoCoord a = at(from), b = at(to);
            file.write(QString("type=street_4_land street_name=\"%1\" flags=%2\n%3 %4\n%5 %4\n")
                           .arg(name)
                           .arg(AF_ALL | flags)
                           .arg(a.lng, 0, 'f', 7)
                           .arg(a.lat, 0, 'f', 7)
                           .arg(b.lng, 0, 'f', 7)
                           .toUtf8());
        };
        add("Harbour Road", 0, 0, entrance);
        add("Harbour Tunnel", AF_UNDERGROUND, entrance, tunnel_end);
        add("Hill Road", 0, tunnel_end, road_end);
        file.close();

        PositionRecord parked;
        parked.fix = {.coord = at(5), .speed = 0, .direction = 90, .valid = true, .timestampSecs = 1718966400};
        m_gui.writeTrack("parked.nmea", {parked});
        QVERIFY(m_receiver.listen(QHostAddress::LocalHost));
        connect(&m_receiver, &QTcpServer::newConnection, this, [this] {
            m_reader.reset(m_receiver.nextPendingConnection());
            m_reader->setParent(nullptr);
            m_since.start();
            m_next.start(1000);
            send();
        });
        connect(&m_next, &QTimer::timeout, this, &TestTunnelGui::send);
        m_gui.start([this](QJsonObject &config) {
            config["mapsets"] = QJsonArray{
                QJsonObject{{"maps", QJsonArray{QJsonObject{{"type", "textfile"}, {"data", "tunnel.txt"}}}}},
            };
            QJsonArray vehicles;
            const QString drive = QString("socket:127.0.0.1:%1").arg(m_receiver.serverPort());
            for (const auto &[name, source] :
                 {std::pair<QString, QString>{"Parked", "file:" + m_gui.dir.filePath("parked.nmea")},
                  {"Drive", drive}}) {
                vehicles.append(QJsonObject{
                    {"name", name},
                    {"enabled", true},
                    {"active", vehicles.isEmpty() ? 1 : 0},
                    {"profilename", "car"},
                    {"source", source},
                    {"interval", 1000},
                    {"follow", 1},
                });
            }
            config["vehicle"] = vehicles;
            /* it is on without a word in the configuration */
            QJsonObject tracking = config["tracking"].toObject();
            QCOMPARE(tracking["tunnels"], QJsonValue(true));
            tracking.remove("tunnels");
            if (!m_on) tracking["tunnels"] = false;
            config["tracking"] = tracking;
        });
        if (QTest::currentTestFailed()) return;
        m_navit = m_gui.navit.get();
        m_layout = m_gui.layout;
    }

    void init() {
        m_navit->set_destination(nullptr, nullptr, 0);
        QTRY_COMPARE(m_gui.destinationCount(), 0);
        m_layout->setState("");
    }

    /** The driver sees where he probably is, and that nobody knows it exactly */
    void goesOn() {
        std::vector<Shown> shown;
        QObject context; /* the signal comes from the core thread, which waits for nothing here */
        QMutex mutex;
        connect(
            &m_navit->getSignals(), &NavitSignals::vehicleMoved, &context,
            [&] {
                const NavitVehicleState state = m_navit->getVehicleState();
                std::lock_guard lock(mutex);
                shown.push_back({state, along(state.position)});
            },
            Qt::DirectConnection);
        drive(road_end - 100);
        if (QTest::currentTestFailed()) return;
        const auto number = route()->number;
        QTRY_VERIFY(m_navit->getVehicleState().speed > speed - 1);
        QVERIFY(!notice());
        auto *navigation = m_layout->findChild<NavigationState *>();
        auto *gauge = m_layout->findChild<SpeedState *>();
        QVERIFY(navigation && gauge);
        QTRY_COMPARE_WITH_TIMEOUT(m_navit->getVehicleState().valid, m_on, 10000 * slower);
        if (m_on) {
            QTRY_VERIFY_WITH_TIMEOUT(m_navit->getVehicleState().estimated, 10000 * slower);
            QTRY_VERIFY(notice() && findText(m_gui.findItem("StreetLabel"), "Harbour Tunnel"));
            QTRY_VERIFY(findText(m_gui.findItem("SpeedGauge"), "–"));
            QVERIFY(!gauge->isSpeedKnown());
        }
        /* and it is as before behind the tunnel */
        QTRY_VERIFY_WITH_TIMEOUT(
            along(m_navit->getVehicleState().position) > tunnel_end + 20 && !m_navit->getVehicleState().estimated,
            20000 * slower);
        QTRY_VERIFY(!notice() && findText(m_gui.findItem("StreetLabel"), "Hill Road"));
        QTRY_VERIFY(gauge->isSpeedKnown());
        context.disconnect();
        disconnect(&m_navit->getSignals(), nullptr, &context, nullptr);
        QCOMPARE(route()->number, number);

        std::lock_guard lock(mutex);
        /* it is still parked or without a position in the beginning */
        shown.erase(shown.begin(), std::ranges::find_if(shown, [](const Shown &s) { return s.state.speed > 1; }));
        QCOMPARE(std::ranges::any_of(shown, [](const Shown &s) { return s.state.estimated; }), m_on);
        QCOMPARE(std::ranges::any_of(shown, [](const Shown &s) { return !s.state.valid; }), !m_on);
        if (!m_on) return;
        double before = 0;
        for (const Shown &now : shown) {
            /* a slow computer reads the track slower than the time passes */
            QVERIFY2(now.place > before - 30 * slower, qPrintable(QString("%1 %2").arg(before).arg(now.place)));
            QVERIFY(!now.state.estimated || (now.place > entrance - 100 && now.place < tunnel_end));
            before = now.place;
        }
    }

    /** Nobody knows whether the vehicle has really arrived */
    void doesNotArriveWithoutAPosition() {
        if (!m_on) QSKIP("There is nothing to test without the estimate");
        drive(tunnel_end - 100);
        if (QTest::currentTestFailed()) return;
        QTRY_VERIFY_WITH_TIMEOUT(
            m_navit->getVehicleState().estimated && along(m_navit->getVehicleState().position) > tunnel_end - 120,
            20000 * slower);
        QCOMPARE(m_gui.destinationCount(), 1);
        QTest::qWait(1500);
        if (m_navit->getVehicleState().estimated) QCOMPARE(m_gui.destinationCount(), 1);
    }

    /** Another vehicle has nothing to do with the tunnel of the last one */
    void endsWithTheVehicle() {
        if (!m_on) QSKIP("There is nothing to test without the estimate");
        drive(road_end - 100);
        if (QTest::currentTestFailed()) return;
        QTRY_VERIFY_WITH_TIMEOUT(m_navit->getVehicleState().estimated, 20000 * slower);
        QVERIFY(m_navit->setVehicle("Parked"));
        QTRY_VERIFY(m_navit->getVehicleState().valid && m_navit->getVehicleState().speed < 1);
        QTest::qWait(1500);
        QVERIFY(!m_navit->getVehicleState().estimated);
        QVERIFY(std::abs(along(m_navit->getVehicleState().position) - 5) < 10);
    }

    void cleanupTestCase() {
        /* the program ends in the middle of the tunnel */
        if (m_navit && m_on && !QTest::currentTestFailed()) {
            init();
            drive(road_end - 100);
            QTRY_VERIFY_WITH_TIMEOUT(m_navit->getVehicleState().estimated, 20000 * slower);
        }
        m_gui.stop();
        QVERIFY2(m_gui.warnings.isEmpty(), qPrintable(m_gui.warnings.join('\n')));
    }
};

int main(int argc, char *argv[]) {
    GuiFixture::prepareEnvironment();
    QGuiApplication app(argc, argv);
    GuiFixture::prepareApplication(app);
    QStringList arguments = QCoreApplication::arguments();
    const bool on = !arguments.removeOne("--off");
    TestTunnelGui test(on);
    return QTest::qExec(&test, arguments);
}

#include "testTunnelGui.moc"
