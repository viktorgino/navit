#include <QFile>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTest>
#include <mutex>

#include "core/core_thread.h"
#include "core/navigation.h"
#include "core/nmea.h"
#include "core/router.h"
#include "core/speech.h"
#include "core/street_flags.h"
#include "navit.h"
#include "navit_fixture.h"
#include "sanitizers.h"

/** Never tells that it has finished */
class EndlessVoice : public NavitSpeechBackend {
   public:
    bool isSpeaking = false;

    QString name() const override { return QStringLiteral("endless"); }
    bool isAvailable() const override { return true; }
    void say(int, const QString &) override { isSpeaking = true; }
    void stop() override { isSpeaking = false; }
};

/** The whole program without a window, a vehicle drives along a recorded track */
class TestVoiceGuidance : public QObject {
    Q_OBJECT

    static constexpr double latitude = 48.1, degree = 111195; /**< A degree has so many meters */

    QTemporaryDir m_dir;
    NavitFixture m_navit;

   private slots:
    void initTestCase() {
        QVERIFY(m_dir.isValid());
        /* 100 km/h on a small street, the distances of the settings are meant for a slow vehicle there */
        QFile track(m_dir.filePath("fast.nmea"));
        QVERIFY(track.open(QIODevice::WriteOnly));
        PositionRecord record;
        record.fix = {.speed = 100, .direction = 0, .valid = true, .timestampSecs = 1700000000};
        for (double y = 100; y < 1970; y += 100 / 3.6) {
            record.fix.coord = {.lat = latitude + y / degree, .lng = 11.5};
            record.fix.timestampSecs++;
            track.write(to_nmea(record));
        }
        track.close();

        m_navit.changeConfig = [&](QJsonObject &config) {
            QJsonArray plugins = config["plugins"].toArray();
            plugins.append(QJsonObject{{"path", "vehicle_file"}, {"active", true}});
            config["plugins"] = plugins;
            config["vehicle"] = QJsonArray{QJsonObject{
                {"name", "Fast"},
                {"enabled", true},
                {"active", 1},
                {"profilename", "car"},
                {"source", "file:" + track.fileName()},
                {"interval", 25}}}; /* again and again */
        };
        const QByteArray street = "type=street_1_city flags=" + QByteArray::number(AF_ALL) + " street_name=";
        const auto place = [](double y, double lng) {
            return QByteArray::number(lng, 'f', 6) + ' ' + QByteArray::number(latitude + y / degree, 'f', 6) + '\n';
        };
        const QString error = m_navit.start(
            street + "\"Long Road\"\n" + place(0, 11.5) + place(2000, 11.5) + street + "\"Turn Street\"\n" +
            place(2000, 11.5) + place(2000, 11.51) + street + "\"Other\"\n" + place(2000, 11.5) + place(2500, 11.5));
        QVERIFY2(error.isEmpty(), qPrintable(error));
    }

    void cleanupTestCase() { m_navit.stop(); }

    /** The speed gets from the vehicle to the navigation, otherwise only the distances of the settings would count */
    void usesTheSpeedOfTheVehicle() {
        Navit &navit = m_navit.navit();
        Navigation *navigation = navit.get_navigation();
        Router *router = navit.get_route();
        QVERIFY(navigation && router);
        std::mutex mutex;
        QStringList prompts;
        std::optional<Maneuver> fast;
        QObject receiver;
        connect(
            navigation, &Navigation::announceRequested, &receiver,
            [&](const QString &text) {
                std::lock_guard lock(mutex);
                prompts << text;
            },
            Qt::DirectConnection);
        connect(
            navigation, &Navigation::nextManeuverChanged, &receiver,
            [&](const Maneuver &next) {
                std::lock_guard lock(mutex);
                if (next.action != ManeuverAction::Right || next.announceLevel != 2) return;
                if (!fast || next.distance > fast->distance) fast = next;
            },
            Qt::DirectConnection);
        /* the vehicle may be anywhere on the track when the route begins */
        const auto isDone = [&] {
            std::lock_guard lock(mutex);
            return prompts.contains("Turn right onto Turn Street") && fast && fast->distance > 600;
        };

        CoreThread::run(
            [&] {
                const std::optional<Point2i> end =
                    from_geo(projection_mg, {.lat = latitude + 2000 / degree, .lng = 11.509});
                if (end) router->setDestination({*end, projection_mg, {}}, false);
            },
            true);
        const bool isFast = QTest::qWaitFor(isDone, 20000);
        CoreThread::run([&] { disconnect(navigation, nullptr, &receiver, nullptr); }, true);

        QVERIFY2(isFast, qPrintable(prompts.join('\n')));
        QCOMPARE(navigation->announceThreshold(type_street_1_city), (AnnounceThreshold{25, 100, 200}));
        /* 25, 10 and 3 seconds are 694, 278 and 83 m */
        QCOMPARE_GE(fast->announceAt.level2, 690);
        QCOMPARE_GE(fast->announceAt.level1, 270);
        QCOMPARE_GE(fast->announceAt.level0, 80);
    }

    /** From the navigation to the voice, and it is quiet as soon as there is no route any more */
    void voiceEndsWithTheRoute() {
        Navit &navit = m_navit.navit();
        SpeechService *speech = navit.get_speech();
        QVERIFY(speech);
        auto recording = std::make_unique<EndlessVoice>();
        const EndlessVoice *voice = recording.get();
        speech->setBackend(std::move(recording));
        speech->setEnabled(true);
        CoreThread::run(
            [&] {
                const std::optional<Point2i> end =
                    from_geo(projection_mg, {.lat = latitude + 2000 / degree, .lng = 11.508});
                if (end) navit.get_route()->setDestination({*end, projection_mg, {}}, false);
            },
            true);
        QTRY_VERIFY_WITH_TIMEOUT(voice->isSpeaking, 20000 * slower);
        CoreThread::run([&] { navit.get_route()->setDestinations({}, false); }, true);
        QCoreApplication::processEvents();
        QVERIFY(!voice->isSpeaking);
        speech->setEnabled(false);
        speech->setBackend(nullptr);
    }
};

QTEST_MAIN(TestVoiceGuidance)
#include "testVoiceGuidance.moc"
