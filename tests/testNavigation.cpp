#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <memory>
#include <vector>

#include "config_loader.h"
#include "core/coordinates.h"
#include "core/navigation.h"
#include "core/router.h"
#include "core/speech.h"
#include "core/tracking.h"
#include "core/vehicle_profile.h"
#include "map_fixture.h"

#include "core/item_type.h"
#include "core/street_flags.h"

namespace {

Point2i makePoint(double lat, double lng) { return *from_geo(projection_mg, {lat, lng}); }

class RecordingSpeechBackend : public NavitSpeechBackend {
   public:
    QStringList utterances;
    bool stopped = false;

    QString name() const override { return QStringLiteral("recording"); }
    bool isAvailable() const override { return true; }
    bool say(const QString &text) override {
        utterances << text;
        return true;
    }
    void stop() override { stopped = true; }
};

}  // namespace

class TestNavigation : public QObject {
    Q_OBJECT

    QTemporaryDir m_dir;
    std::vector<VehicleProfile> m_profiles;

    const VehicleProfile *profile(const QString &name) const {
        for (const VehicleProfile &p : m_profiles) {
            if (p.name == name) return &p;
        }
        return nullptr;
    }

    struct SyntheticMap {
        Map map;
        MapSet mapset;
    };

    SyntheticMap openTextMap(const QString &filename, const QByteArray &content) {
        const QString path = m_dir.filePath(filename);
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly)) return {};
        file.write(content);
        file.close();
        Map map = MapFixture::open("textfile", path);
        if (!map) return {};
        return {map, MapSet({map})};
    }

   private slots:
    void initTestCase() {
        QVERIFY(m_dir.isValid());
        QVERIFY(MapFixture::init());

        NavitVehicleProfilesConfig config;
        QString error;
        QVERIFY2(
            ConfigLoader::loadVehicleProfiles(NAVIT_TEST_CONFIG_DIR "/navit_vehicleprofiles.json", config, &error),
            qPrintable(error));
        m_profiles = VehicleProfile::fromConfig(config);
        QVERIFY(profile("car") != nullptr);
        QVERIFY(profile("pedestrian") != nullptr);
        QVERIFY(profile("bike") != nullptr);
    }

    /** Maneuver sequence on search_test.bin (Ringallee -> Hauptstraße -> Hafenweg + reverse + pedestrian) */
    void maneuverSequenceOnSearchTest() {
        const Map map = MapFixture::open("binfile", "search_test.bin");
        QVERIFY(map);
        const MapSet mapset({map});

        Router router;
        router.setMapSet(mapset);
        router.setProjection(projection_mg);
        router.setProfile(profile("car"));

        Navigation nav;
        nav.setRouter(&router);

        QSignalSpy maneuversSpy(&nav, &Navigation::maneuversUpdated);
        QSignalSpy nextSpy(&nav, &Navigation::nextManeuverChanged);
        QSignalSpy announceSpy(&nav, &Navigation::announceRequested);

        router.setPosition(makePoint(48.0970, 11.4993), projection_mg, false);
        router.setDestination({makePoint(48.1030, 11.5031), projection_mg, {}}, false);

        QCOMPARE(nav.status(), NavigationStatus::Routing);
        QVERIFY(maneuversSpy.count() >= 1);
        QVERIFY(nextSpy.count() >= 1);
        QVERIFY(announceSpy.count() >= 1);

        const QList<Maneuver> list = nav.maneuvers();
        QVERIFY2(list.size() >= 2, QByteArray::number(list.size()));

        // Verify left turn onto Hafenweg and final arrival
        bool foundHafenwegLeft = false;
        for (const Maneuver &m : list) {
            if (m.streetName == QStringLiteral("Hafenweg") && m.action == ManeuverAction::Left) {
                foundHafenwegLeft = true;
                QCOMPARE(m.iconId, QStringLiteral("nav_left_2"));
                QVERIFY(m.distance > 400 && m.distance < 700);
                QVERIFY(m.longText.contains(QStringLiteral("Hafenweg")));
            }
        }
        QVERIFY(foundHafenwegLeft);
        QCOMPARE(list.last().action, ManeuverAction::Arrive);
        QCOMPARE(list.last().iconId, QStringLiteral("nav_destination"));
        QVERIFY(list.last().distance > 800);
    }

    /** Roundabout merging and exit counting (1st, 2nd, and 3rd exit on a 4-arm roundabout) */
    void roundaboutExitNumbers() {
        // 4-node counter-clockwise (right-hand traffic) roundabout centered around (48.105, 11.505):
        //   South(11.505, 48.104) -> East(11.506, 48.105) -> North(11.505, 48.106) -> West(11.504, 48.105) -> South
        // 4 arms:
        //   Entry from South:  (11.505, 48.101) -> (11.505, 48.104)
        //   Exit 1 East:       (11.506, 48.105) -> (11.509, 48.105)  ("East Road")
        //   Exit 2 North:      (11.505, 48.106) -> (11.505, 48.109)  ("North Road")
        //   Exit 3 West:       (11.504, 48.105) -> (11.501, 48.105)  ("West Road")
        const QByteArray rbFlags = QByteArray::number(AF_ALL | AF_ONEWAY | AF_ROUNDABOUT);
        const QByteArray mapContent =
            "type=street_3_city street_name=\"South Approach\"\n11.5050 48.1010\n11.5050 48.1040\n"
            "type=street_3_city street_name=\"East Road\"\n11.5060 48.1050\n11.5090 48.1050\n"
            "type=street_3_city street_name=\"North Road\"\n11.5050 48.1060\n11.5050 48.1090\n"
            "type=street_3_city street_name=\"West Road\"\n11.5040 48.1050\n11.5010 48.1050\n"
            "type=street_3_city flags=" +
            rbFlags +
            "\n11.5050 48.1040\n11.5060 48.1050\n"
            "type=street_3_city flags=" +
            rbFlags +
            "\n11.5060 48.1050\n11.5050 48.1060\n"
            "type=street_3_city flags=" +
            rbFlags +
            "\n11.5050 48.1060\n11.5040 48.1050\n"
            "type=street_3_city flags=" +
            rbFlags + "\n11.5040 48.1050\n11.5050 48.1040\n";

        const SyntheticMap m = openTextMap("roundabout.txt", mapContent);
        QVERIFY(m.map);

        const auto checkExit = [&](double dstLat, double dstLng, int expectedExit, const QString &expectedStreet) {
            Router router;
            router.setMapSet(m.mapset);
            router.setProfile(profile("car"));
            Navigation nav;
            nav.setRouter(&router);

            router.setPosition(makePoint(48.1015, 11.5050), projection_mg, false);
            router.setDestination({makePoint(dstLat, dstLng), projection_mg, {}}, false);

            const QList<Maneuver> list = nav.maneuvers();
            QCOMPARE(list.size(), 2);  // Collapsed into 1 RoundaboutExit + 1 Arrive
            QCOMPARE(list[0].action, ManeuverAction::RoundaboutExit);
            QCOMPARE(list[0].exitNumber, expectedExit);
            QCOMPARE(list[0].streetName, expectedStreet);
            QCOMPARE(list[0].iconId, QString("nav_roundabout_r%1").arg(expectedExit));
            QCOMPARE(list[1].action, ManeuverAction::Arrive);
        };

        checkExit(48.1050, 11.5085, 1, QStringLiteral("East Road"));
        checkExit(48.1085, 11.5050, 2, QStringLiteral("North Road"));
        checkExit(48.1050, 11.5015, 3, QStringLiteral("West Road"));
    }

    /** Announcement distance thresholds (level2 -> level1 -> level0) with zero duplicate spam */
    void announcementThresholdsNoSpam() {
        // Long approach road (1 km north) then right turn east onto "Turn Street" (400 m)
        const SyntheticMap m = openTextMap(
            "announce.txt",
            "type=street_3_city street_name=\"Long Road\"\n11.5000 48.1000\n11.5000 48.1090\n"
            "type=street_3_city street_name=\"Turn Street\"\n11.5000 48.1090\n11.5050 48.1090\n"
            "type=street_3_city street_name=\"Straight On\"\n11.5000 48.1090\n11.5000 48.1120\n");
        QVERIFY(m.map);

        Router router;
        router.setMapSet(m.mapset);
        router.setProfile(profile("car"));

        Navigation nav;
        // street_3_city thresholds: level0=50, level1=200, level2=500
        nav.setAnnounceThreshold(type_street_3_city, {50, 200, 500});
        nav.setRouter(&router);

        QSignalSpy announceSpy(&nav, &Navigation::announceRequested);

        // Start 800 m before turn (beyond level2=500) -> 1 initial route start announcement
        router.setPosition(makePoint(48.1018, 11.5000), projection_mg, false);
        router.setDestination({makePoint(48.1090, 11.5040), projection_mg, {}}, false);
        QCOMPARE(announceSpy.count(), 1);
        QCOMPARE(nav.nextManeuver()->action, ManeuverAction::Right);

        // Move to 650 m (still > 500 m) -> NO announcement
        router.setPosition(makePoint(48.1032, 11.5000), projection_mg, false);
        QCOMPARE(announceSpy.count(), 1);

        // Cross into level2 band (450 m) -> 1 prepare announcement
        router.setPosition(makePoint(48.1050, 11.5000), projection_mg, false);
        QCOMPARE(announceSpy.count(), 2);
        QCOMPARE(nav.nextManeuver()->announceLevel, 2);

        // Move within level2 band (350 m, 280 m) -> ZERO duplicate spam!
        router.setPosition(makePoint(48.1059, 11.5000), projection_mg, false);
        router.setPosition(makePoint(48.1065, 11.5000), projection_mg, false);
        QCOMPARE(announceSpy.count(), 2);

        // Cross into level1 band (160 m) -> 1 approaching announcement
        router.setPosition(makePoint(48.1076, 11.5000), projection_mg, false);
        QCOMPARE(announceSpy.count(), 3);
        QCOMPARE(nav.nextManeuver()->announceLevel, 1);

        // Move within level1 band (100 m) -> NO spam
        router.setPosition(makePoint(48.1081, 11.5000), projection_mg, false);
        QCOMPARE(announceSpy.count(), 3);

        // Cross into level0 band (30 m) -> 1 immediate ("now") announcement without "In X meters"
        router.setPosition(makePoint(48.10875, 11.5000), projection_mg, false);
        QCOMPARE(announceSpy.count(), 4);
        QCOMPARE(nav.nextManeuver()->announceLevel, 0);
        const QString nowPhrase = announceSpy.last().first().toString();
        QVERIFY2(!nowPhrase.startsWith(QStringLiteral("In ")), qPrintable(nowPhrase));
        QVERIFY2(nowPhrase.contains(QStringLiteral("Turn Street")), qPrintable(nowPhrase));
    }

    /** The maneuvers are the same everywhere on a street, also at its very end */
    void noManeuverAtTheEndOfAStreet() {
        const SyntheticMap m = openTextMap(
            "straight.txt",
            "type=street_3_city street_name=\"West Road\"\n11.5000 48.1000\n11.5050 48.1000\n"
            "type=street_3_city street_name=\"East Road\"\n11.5050 48.1000\n11.5100 48.1000\n"
            "type=street_3_city street_name=\"Side Street\"\n11.5050 48.1000\n11.5050 48.1050\n");
        QVERIFY(m.map);
        Router router;
        router.setMapSet(m.mapset);
        router.setProfile(profile("car"));
        Navigation nav;
        nav.setRouter(&router);
        router.setPosition(makePoint(48.1000, 11.5010), projection_mg, false);
        router.setDestination({makePoint(48.1000, 11.5090), projection_mg, {}}, false);
        const int length = nav.maneuvers().last().distance;
        QCOMPARE(length, router.result()->totalDistance);

        for (const double lng : {11.5010, 11.5030, 11.5050, 11.5070}) {
            router.setPosition(makePoint(48.1000, lng), projection_mg, false);
            const QList<Maneuver> list = nav.maneuvers();
            QCOMPARE(list.size(), 1);
            QCOMPARE(list[0].action, ManeuverAction::Arrive);
            QCOMPARE(list[0].distance, router.state().progress.remainingDistance);
            QCOMPARE(list[0].duration, router.state().progress.remainingTime);
        }
        QVERIFY(nav.maneuvers().last().distance < length / 2);
    }

    /** Load navit.json announce config and verify upstream bicycle/pedestrian thresholds */
    void loadsNavitJsonAnnounceThresholds() {
        NavitConfig cfg;
        QString error;
        QVERIFY2(ConfigLoader::loadNavit(NAVIT_TEST_CONFIG_DIR "/navit.json", cfg, &error), qPrintable(error));

        Navigation nav;
        nav.loadConfig(cfg.navigation);
        QCOMPARE(nav.announceThreshold(type_cycleway), (AnnounceThreshold{30, 100, 200}));
        QCOMPARE(nav.announceThreshold(type_footway), (AnnounceThreshold{30, 100, 200}));
        QCOMPARE(nav.announceThreshold(type_path), (AnnounceThreshold{20, 75, 150}));
        QCOMPARE(nav.announceThreshold(type_steps), (AnnounceThreshold{10, 30, 50}));
        QCOMPARE(nav.announceThreshold(type_roundabout), (AnnounceThreshold{25, 100, 200}));
        QCOMPARE(nav.announceThreshold(type_ferry), (AnnounceThreshold{50, 200, 500}));
        QCOMPARE(nav.announceThreshold(type_highway_land), (AnnounceThreshold{300, 1000, 2000}));
    }

    /** Distance formatting for metric and imperial units */
    void distanceFormatting() {
        QCOMPARE(Navigation::formatDistance(35, false), QStringLiteral("35 meters"));
        QCOMPARE(Navigation::formatDistance(154, false), QStringLiteral("150 meters"));
        QCOMPARE(Navigation::formatDistance(420, false), QStringLiteral("400 meters"));
        QCOMPARE(Navigation::formatDistance(1500, false), QStringLiteral("1.5 km"));
        QCOMPARE(Navigation::formatDistance(12400, false), QStringLiteral("12 km"));
        QVERIFY(Navigation::formatDistance(100, true).contains(QStringLiteral("feet")));
        QVERIFY(Navigation::formatDistance(3219, true).contains(QStringLiteral("2.0 miles")));
    }

    /** SpeechService: custom backend, enabled toggle, null backend, cmdline backend, and Qt6::TextToSpeech */
    void speechServiceBackends() {
        SpeechService speech;

        // 1. Custom recording backend wired to Navigation::announceRequested
        auto recorder = std::make_unique<RecordingSpeechBackend>();
        RecordingSpeechBackend *rawRec = recorder.get();
        speech.setBackend(std::move(recorder));
        QCOMPARE(speech.backendName(), QStringLiteral("recording"));
        QVERIFY(speech.isAvailable());

        QSignalSpy spokenSpy(&speech, &SpeechService::spoken);
        QVERIFY(speech.speak(QStringLiteral("Turn left onto Hauptstraße")));
        QCOMPARE(spokenSpy.count(), 1);
        QCOMPARE(rawRec->utterances, QStringList{QStringLiteral("Turn left onto Hauptstraße")});
        QCOMPARE(speech.lastSpoken(), QStringLiteral("Turn left onto Hauptstraße"));

        // Disabled speech suppresses output
        speech.setEnabled(false);
        QVERIFY(!speech.speak(QStringLiteral("Muted")));
        QCOMPARE(spokenSpy.count(), 1);
        speech.setEnabled(true);

        // 2. Null backend
        NavitSpeechConfig nullCfg;
        nullCfg.type = QStringLiteral("null");
        speech.configure(nullCfg);
        QCOMPARE(speech.backendName(), QStringLiteral("null"));
        QVERIFY(speech.speak(QStringLiteral("Logged phrase")));

        // 3. Cmdline backend (validates command parsing & clean lifecycle on destroy/stop)
        NavitSpeechConfig cmdCfg;
        cmdCfg.type = QStringLiteral("cmdline");
        cmdCfg.cmdline = QStringLiteral("espeak-ng -v en \"%s\"");
        speech.configure(cmdCfg);
        QCOMPARE(speech.backendName(), QStringLiteral("cmdline"));
        QVERIFY(speech.isAvailable());

        // 4. Primary Qt6::TextToSpeech backend (instantiates cleanly on Windows/Linux, falls back to null if no engine)
        NavitSpeechConfig qtCfg;
        qtCfg.type = QStringLiteral("qt");
        qtCfg.volume = 0.0;  // Silent in automated CI/tests
        speech.configure(qtCfg);
        QVERIFY(speech.backendName() == QStringLiteral("qt") || speech.backendName() == QStringLiteral("null"));
        QVERIFY(speech.isAvailable());
        QVERIFY(speech.speak(QStringLiteral("Navigation ready")));
        speech.stop();
    }
};

QTEST_MAIN(TestNavigation)
#include "testNavigation.moc"
