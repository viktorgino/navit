#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonObject>
#include <QMutex>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>

#include <algorithm>
#include <memory>
#include <vector>

#include "core/core_thread.h"
#include "core/nmea.h"
#include "core/street_flags.h"
#include "graphics/gui/alertstate.h"
#include "gui_fixture.h"

/** Collects what the driver would hear */
class WrittenVoice : public NavitSpeechBackend {
    QMutex &m_mutex;
    QStringList &m_texts;

   public:
    WrittenVoice(QMutex &mutex, QStringList &texts) : m_mutex(mutex), m_texts(texts) {}
    QString name() const override { return QStringLiteral("written"); }
    bool isAvailable() const override { return true; }
    void say(int number, const QString &text) override {
        {
            std::lock_guard lock(m_mutex);
            m_texts << text;
        }
        emit begun(number);
        emit finished(number);
    }
};

/** The whole program on two roads, one with a level crossing and a camera, and one in a country without cameras */
class TestAlertGui : public QObject {
    Q_OBJECT

    static constexpr double speed = 108; /**< In km/h, 30 m per second */
    /** Along the first road in meters */
    static constexpr double crossing = 500, camera = 1300, road_end = 4000;

    struct Shown {
        NavitVehicleState state;
        double place; /**< Along the road */
    };

    GuiFixture m_gui;
    Navit *m_navit = nullptr;
    QQuickItem *m_layout = nullptr;
    QMutex m_mutex; /**< For the ones below, other threads change them */
    QStringList m_spoken;
    std::vector<Shown> m_shown;

    /* The receiver: another program tells the positions, with the real time */
    QTcpServer m_receiver;
    QTimer m_next;
    QElapsedTimer m_since;
    std::unique_ptr<QTcpSocket> m_reader;
    double m_lat = 51.5, m_from = 5;

    static double along(const coord_geo &position) { return (position.lng - 2) * 69299; }
    static double lng(double meters) { return 2 + meters / 69299; }

    PositionRecord record(double place, double kmh) const {
        PositionRecord ret;
        ret.fix = {
            .coord = {.lat = m_lat, .lng = lng(place)},
            .speed = kmh,
            .direction = 90,
            .valid = true,
            .timestampSecs = 1718966400 + m_since.elapsed() / 1000};
        return ret;
    }
    void send() {
        if (m_reader) m_reader->write(to_nmea(record(m_from + speed / 3.6 * m_since.elapsed() / 1000, speed)));
    }

    /** Begin a drive on one of the roads */
    void drive(double lat, double from) {
        QVERIFY(m_gui.setVehicle("Parked"));
        QTRY_VERIFY(m_navit->getVehicleState().valid && m_navit->getVehicleState().speed < 1);
        m_lat = lat;
        m_from = from;
        {
            std::lock_guard lock(m_mutex);
            m_spoken.clear();
            m_shown.clear();
        }
        QVERIFY(m_gui.setVehicle("Drive"));
        QTRY_VERIFY(m_navit->getVehicleState().speed > speed - 1);
    }
    /** @return Whether the vehicle is behind a place of its road */
    bool isBehind(double place) const {
        const NavitVehicleState state = m_navit->getVehicleState();
        return state.valid && state.speed > 1 && along(state.position) > place;
    }
    QStringList spoken() {
        std::lock_guard lock(m_mutex);
        return m_spoken;
    }
    /** All positions with an alert until now */
    std::vector<Shown> alerts() {
        std::lock_guard lock(m_mutex);
        std::vector<Shown> ret;
        std::ranges::copy_if(
            m_shown, std::back_inserter(ret), [](const Shown &s) { return s.state.alert.has_value(); });
        return ret;
    }
    QQuickItem *sign() const { return m_layout->findChild<QQuickItem *>("alertSign"); }
    QQuickItem *pin() const { return m_layout->findChild<QQuickItem *>("alertPin"); }

   private slots:
    void initTestCase() {
        QFile file(m_gui.dir.filePath("alerts.txt"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        const auto point = [&](const char *type, double place, double lat) {
            file.write(QString("%1 %2 type=%3\n").arg(lng(place), 0, 'f', 7).arg(lat, 0, 'f', 7).arg(type).toUtf8());
        };
        /* the points come first, otherwise they would belong to the street before them */
        point("poi_level_crossing", crossing, 51.5);
        point("tec_common", camera, 51.50003);
        point("tec_common", crossing, 51.60003);
        const auto road = [&](const char *name, int country, double lat, std::vector<double> places) {
            file.write(QString("type=street_4_land street_name=\"%1\" flags=%2 country_id=%3\n")
                           .arg(name)
                           .arg(AF_ALL)
                           .arg(country)
                           .toUtf8());
            for (const double place : places)
                file.write(QString("%1 %2\n").arg(lng(place), 0, 'f', 7).arg(lat, 0, 'f', 7).toUtf8());
        };
        road("Station Road", 826, 51.5, {0, crossing, road_end});
        road("Bahnhofstraße", 276, 51.6, {0, road_end});
        road("Old Map Road", 0, 51.7, {0, road_end});
        file.write(
            QString("type=rail\n%1 51.4980000\n%1 51.5000000\n%1 51.5020000\n").arg(lng(crossing), 0, 'f', 7).toUtf8());
        file.close();

        m_since.start();
        m_gui.writeTrack("parked.nmea", {record(5, 0)});
        QVERIFY(m_receiver.listen(QHostAddress::LocalHost));
        connect(&m_receiver, &QTcpServer::newConnection, this, [this] {
            m_reader.reset(m_receiver.nextPendingConnection());
            m_reader->setParent(nullptr);
            m_since.start();
            m_next.start(1000);
            send();
        });
        connect(&m_next, &QTimer::timeout, this, &TestAlertGui::send);
        m_gui.start([this](QJsonObject &config) {
            config["mapsets"] = QJsonArray{
                QJsonObject{{"maps", QJsonArray{QJsonObject{{"type", "textfile"}, {"data", "alerts.txt"}}}}},
            };
            QJsonArray vehicles;
            for (const auto &[name, source] :
                 {std::pair<QString, QString>{"Parked", "file:" + m_gui.dir.filePath("parked.nmea")},
                  {"Drive", QString("socket:127.0.0.1:%1").arg(m_receiver.serverPort())}}) {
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
        });
        if (QTest::currentTestFailed()) return;
        m_navit = m_gui.navit.get();
        m_layout = m_gui.layout;
        m_navit->get_speech()->setBackend(std::make_unique<WrittenVoice>(m_mutex, m_spoken));
        connect(
            &m_navit->getSignals(), &NavitSignals::vehicleMoved, this,
            [this] {
                const NavitVehicleState state = m_navit->getVehicleState();
                std::lock_guard lock(m_mutex);
                m_shown.push_back({state, along(state.position)});
            },
            Qt::DirectConnection);
        QVERIFY(sign() && pin());
    }

    /** The settings can only be used while the vehicle stands, so the country has to be known then */
    void knowsTheCountryWhileStanding() {
        QTRY_COMPARE_WITH_TIMEOUT(m_navit->getVehicleState().country, 826, 10000 * slower);
        QCOMPARE(m_navit->getVehicleState().speed, 0);
        auto *state = m_layout->findChild<AlertState *>();
        QVERIFY(state);
        QTRY_COMPARE(state->cameraNotice(), QString());
    }

    /** It comes in time, it is said once, and it is gone behind the place. There is no route. */
    void levelCrossing() {
        m_navit->zoom_level(5, nullptr); /* the crossing is some way from the vehicle on the screen */
        drive(51.5, 5);
        if (QTest::currentTestFailed()) return;
        QTRY_VERIFY_WITH_TIMEOUT(sign()->isVisible(), 10000 * slower);
        QVERIFY(sign()->property("image").toString().startsWith("crossing"));
        QVERIFY(sign()->property("distance").toString().endsWith(" m"));
        /* the mark is on the map until the arrow of the vehicle is there */
        QTRY_VERIFY(pin()->isVisible());
        QTRY_VERIFY_WITH_TIMEOUT(isBehind(crossing + 30), 40000 * slower);
        QTRY_VERIFY(!sign()->isVisible());
        QVERIFY(!pin()->isVisible());

        const std::vector<Shown> all = alerts();
        QVERIFY(!all.empty());
        int last = 1000;
        for (const Shown &now : all) {
            QCOMPARE(now.state.alert->kind, AlertKind::LevelCrossing);
            QCOMPARE(now.state.alert->number, all.front().state.alert->number);
            QCOMPARE_LE(now.state.alert->distance, last);
            QCOMPARE_LE(std::abs(now.place + now.state.alert->distance - crossing), 15);
            last = now.state.alert->distance;
        }
        QCOMPARE_GE(all.front().state.alert->distance, 150);
        QCOMPARE(spoken().size(), 1);
        QVERIFY2(spoken().first().startsWith("Level crossing in "), qPrintable(spoken().first()));
        QCOMPARE(all.front().state.country, 826);
    }

    /** Nobody gets them without asking for it. What is switched on works at once, and without the voice it is silent.
     */
    void cameraIfItIsWanted() {
        auto *state = m_layout->findChild<AlertState *>();
        QVERIFY(state && !state->hasSpeedCameras());
        drive(51.5, 700);
        if (QTest::currentTestFailed()) return;
        QTRY_VERIFY_WITH_TIMEOUT(isBehind(camera - 200), 30000 * slower);
        QCOMPARE(state->cameraNotice(), QString());
        QVERIFY(alerts().empty() && !sign()->isVisible());

        state->setSpeedCameras(true);
        state->setVoice(false);
        drive(51.5, 900);
        if (QTest::currentTestFailed()) return;
        QTRY_VERIFY_WITH_TIMEOUT(sign()->isVisible(), 20000 * slower);
        QCOMPARE(sign()->property("image").toString(), "camera");
        QTRY_VERIFY_WITH_TIMEOUT(isBehind(camera + 30), 40000 * slower);
        QTRY_VERIFY(!sign()->isVisible());
        QCOMPARE(spoken(), QStringList());
    }

    /** The setting doesn't matter where they are forbidden, and the driver can see why */
    void noCameraWhereItIsForbidden() {
        auto *state = m_layout->findChild<AlertState *>();
        state->setSpeedCameras(true);
        drive(51.6, 5);
        if (QTest::currentTestFailed()) return;
        QTRY_VERIFY_WITH_TIMEOUT(isBehind(crossing + 30), 40000 * slower);
        QCOMPARE(m_navit->getVehicleState().country, 276);
        QVERIFY(alerts().empty());
        QTRY_VERIFY2(state->cameraNotice().contains("Germany"), qPrintable(state->cameraNotice()));
    }

    /** The older maps don't know the countries. That doesn't change after a while, so the notice is another one. */
    void noCameraWithoutACountry() {
        auto *state = m_layout->findChild<AlertState *>();
        drive(51.7, 5);
        if (QTest::currentTestFailed()) return;
        QTRY_COMPARE(m_navit->getVehicleState().country, 0);
        QTRY_VERIFY2(state->cameraNotice().contains("the map doesn't tell"), qPrintable(state->cameraNotice()));
    }

    void cleanupTestCase() {
        /* the program ends while it looks for what is ahead */
        if (m_navit && !QTest::currentTestFailed()) drive(51.5, 5);
        m_gui.stop();
        QVERIFY2(m_gui.warnings.isEmpty(), qPrintable(m_gui.warnings.join('\n')));
    }
};

int main(int argc, char *argv[]) {
    GuiFixture::prepareEnvironment();
    QGuiApplication app(argc, argv);
    GuiFixture::prepareApplication(app);
    TestAlertGui test;
    return QTest::qExec(&test, argc, argv);
}

#include "testAlertGui.moc"
