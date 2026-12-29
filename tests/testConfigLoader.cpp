#include <QDir>
#include <QColor>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryFile>
#include <QRegularExpression>
#include <QTest>
#include <QVariantMap>

#include <config_loader.h>

#include "core/cached_file.h"

class TestConfigLoader : public QObject {
    Q_OBJECT

   private slots:
    void missingFileReturnsError() {
        NavitConfig cfg;
        QString err;
        QVERIFY(!ConfigLoader::loadNavit(QStringLiteral("nonexistent_navit_config_12345.json"), cfg, &err));
        QVERIFY(!err.isEmpty());
    }

    void malformedJsonReturnsError() {
        QTemporaryFile tmp;
        QVERIFY(tmp.open());
        tmp.write("{ invalid json !!!");
        tmp.flush();

        NavitConfig cfg;
        QString err;
        QVERIFY(!ConfigLoader::loadNavit(tmp.fileName(), cfg, &err));
        QVERIFY(!err.isEmpty());
    }

    void loadsValidNavitJson() {
        const QString path = QStringLiteral(NAVIT_TEST_CONFIG_DIR "/navit.json");
        NavitConfig cfg;
        QString err;
        QVERIFY2(ConfigLoader::loadNavit(path, cfg, &err), qPrintable(err));
        QVERIFY(!cfg.plugins.empty());
        QVERIFY(!cfg.default_layout.isEmpty());
        QCOMPARE(cfg.renderer, "gpu");
        QVERIFY(!cfg.performance.getPreset());
        const PerformanceValues values = cfg.performance.values(PerformancePreset::High);
        QCOMPARE(std::size_t(values.map_cache_mb) << 20, FileCache::default_capacity);
        QVERIFY(cfg.tracking.tunnels && NavitTrackingConfig().tunnels);
        /* nothing is loaded from the internet unless somebody wants it */
        QCOMPARE(cfg.map_manager.catalog, QString());
        QCOMPARE(cfg.map_manager.folder, "$NAVIT_MAPS_DIR");
        /* Navit doesn't connect to the internet without being asked */
        QVERIFY(!cfg.map_manager.check_updates);
        QVERIFY(cfg.map_manager.wifi_only);
        QCOMPARE(cfg.speech.voices.catalog, QString());
        QCOMPARE(cfg.speech.voices.folder, "$NAVIT_VOICES_DIR");
        QCOMPARE(cfg.speech.voices.engine.program, QString());
        // "center": "4808 N 1134 E" -> ~48.1333 N, 11.5667 E
        QVERIFY(qAbs(cfg.center.lat - 48.1333) < 0.05);
        QVERIFY(qAbs(cfg.center.lng - 11.5667) < 0.05);
    }

    void loadsValidModernLayoutAndRange() {
        const QString path = QStringLiteral(NAVIT_TEST_CONFIG_DIR "/navit_layout_car_modern.json");
        Layout layout;
        QString err;
        QVERIFY2(ConfigLoader::loadLayout(path, layout, &err), qPrintable(err));
        QVERIFY(!layout.getCursors().empty());
        QVERIFY(layout.getCursors()[0].getItemgra().size() >= 2);

        LayoutRange *sr = layout.getCursors()[0].getItemgra()[1].getSpeedRange();
        QCOMPARE(sr->getMin(), 3);
        QCOMPARE(sr->getMax(), 32767);
    }

    void disabledLayersAreNotActive() {
        Layout layout;
        QString err;
        QVERIFY2(
            ConfigLoader::loadLayout(
                QStringLiteral(NAVIT_TEST_CONFIG_DIR "/navit_layout_car_modern.json"), layout, &err),
            qPrintable(err));
        QStringList disabled;
        for (LayoutLayer &layer : layout.getLayers()) {
            if (!layer.getActive()) disabled << layer.getName();
        }
        QCOMPARE(disabled, QStringList{"Unknown"});
    }

    void selectsRenderer_data() {
        QTest::addColumn<QString>("configured");
        QTest::addColumn<QByteArray>("environment");
        QTest::addColumn<QString>("expected");

        QTest::newRow("default") << QString() << QByteArray() << "gpu";
        QTest::newRow("cpu") << "cpu" << QByteArray() << "cpu";
        QTest::newRow("quick3d") << "quick3d" << QByteArray() << "quick3d";
        QTest::newRow("gpu") << "gpu" << QByteArray() << "gpu";
        QTest::newRow("unknown") << "opengl" << QByteArray() << "gpu";
        QTest::newRow("environment") << "cpu" << QByteArray("quick3d") << "quick3d";
        QTest::newRow("unknown environment") << "quick3d" << QByteArray("opengl") << "quick3d";
    }

    void selectsRenderer() {
        QFETCH(QString, configured);
        QFETCH(QByteArray, environment);
        QFETCH(QString, expected);

        if (configured == "opengl" || environment == "opengl")
            QTest::ignoreMessage(QtWarningMsg, QRegularExpression("Unknown renderer \"opengl\""));
        NavitConfig config;
        if (!configured.isEmpty()) config.renderer = configured;
        if (!environment.isEmpty()) qputenv("NAVIT_RENDERER", environment);
        const QString renderer = config.getRenderer();
        qunsetenv("NAVIT_RENDERER");
        QCOMPARE(renderer, expected);
    }

    void parsesRangeFormatsAndRejectsInvalid() {
        struct RangeCase {
            const char *input;
            bool expectedOk;
            int expectedMin;
            int expectedMax;
        };
        const RangeCase cases[] = {
            {"5", true, 5, 5},     {"-10", true, 0, 10}, {"3-", true, 3, 32767},
            {"0-18", true, 0, 18}, {"abc", false, 0, 0},
        };

        for (const RangeCase &tc : cases) {
            QTemporaryFile tmp;
            QVERIFY(tmp.open());
            const QByteArray json = QByteArrayLiteral(
                                        "{\"name\":\"TestLayout\",\"layers\":[{\"name\":\"L\",\"itemgraphs\":[{"
                                        "\"order\":\"") +
                                    tc.input + QByteArrayLiteral("\"}]}]}");
            tmp.write(json);
            tmp.flush();

            Layout layout;
            QString err;
            const bool ok = ConfigLoader::loadLayout(tmp.fileName(), layout, &err);
            QCOMPARE(ok, tc.expectedOk);
            if (tc.expectedOk) {
                QVERIFY2(ok, qPrintable(err));
                QCOMPARE(layout.getLayers().size(), 1);
                QCOMPARE(layout.getLayers()[0].getItemgraphs().size(), 1);
                LayoutRange *r = layout.getLayers()[0].getItemgraphs()[0].getOrder();
                QCOMPARE(r->getMin(), tc.expectedMin);
                QCOMPARE(r->getMax(), tc.expectedMax);
            }
            else {
                QVERIFY(!err.isEmpty());
            }
        }
    }

    void loadsAllLayouts() {
        QStringList names, other_layouts;
        for (const QFileInfo &file : QDir(NAVIT_TEST_CONFIG_DIR).entryInfoList({"navit_layout_*.json"})) {
            Layout layout;
            QString error;
            QVERIFY2(ConfigLoader::loadLayout(file.filePath(), layout, &error), qPrintable(error));
            QVERIFY2(!names.contains(layout.getName()), qPrintable(layout.getName()));
            names << layout.getName();
            other_layouts << layout.getDaylayout() << layout.getNightlayout();
            QVERIFY2(!layout.getLayers().empty(), qPrintable(file.fileName()));
            for (LayoutLayer &layer : layout.getLayers()) {
                for (LayoutItemGraph &itemgraph : layer.getItemgraphs()) {
                    QVERIFY2(!itemgraph.getElements().empty(), qPrintable(layout.getName() + layer.getName()));
                    QVERIFY2(
                        !itemgraph.getItemTypes().contains(type_none),
                        qPrintable(layout.getName() + " has an unknown item in " + layer.getName()));
                }
            }
        }
        QCOMPARE(names, QStringList({"Bike", "Car", "Car-Android", "Car-dark", "Car-Modern", "Car-simple", "T@H"}));
        other_layouts.removeAll("");
        QCOMPARE(other_layouts, QStringList({"Car-dark", "Car"}));
    }

    void parsesColors_data() {
        QTest::addColumn<QString>("text");
        QTest::addColumn<QColor>("expected");
        QTest::newRow("opaque") << "#cc7766" << QColor(0xcc, 0x77, 0x66);
        QTest::newRow("alpha is the last part") << "#cc776699" << QColor(0xcc, 0x77, 0x66, 0x99);
        QTest::newRow("invisible") << "#00000000" << QColor(0, 0, 0, 0);
        QTest::newRow("name") << "red" << QColor(0xff, 0, 0);
        QTest::newRow("invalid") << "#xyzxyz" << QColor();
        QTest::newRow("empty") << "" << QColor();
    }

    void parsesColors() {
        QFETCH(QString, text);
        QFETCH(QColor, expected);
        QTemporaryFile file;
        QVERIFY(file.open());
        file.write(QJsonDocument(QJsonObject{{"name", "Test"}, {"color", text}, {"no_map_color", "#123456"}}).toJson());
        file.flush();
        Layout layout;
        QCOMPARE(layout.noMapColor(), Layout::defaultNoMapColor(QColor()));
        QString error;
        QCOMPARE(ConfigLoader::loadLayout(file.fileName(), layout, &error), expected.isValid());
        QCOMPARE(error.isEmpty(), expected.isValid());
        if (!expected.isValid()) return;
        QCOMPARE(layout.getColor(), expected);
        QCOMPARE(layout.noMapColor(), QColor(0x12, 0x34, 0x56));
    }

    void requiredProperties_data() {
        QTest::addColumn<QByteArray>("json");
        QTest::addColumn<QString>("error");
        QTest::newRow("name of the layout") << QByteArray(R"({"layers": []})") << "'name' is missing on Layout";
        QTest::newRow("size of the cursor")
            << QByteArray(R"({"name": "a", "cursors": [{"w": 5}]})") << "'h' is missing on LayoutCursor";
        QTest::newRow("type of an element")
            << QByteArray(R"({"name": "a", "layers": [{"itemgraphs": [{"elements": [{"type": "x"}]}]}]})")
            << "Unsupported item graph element type: 'x'";
        QTest::newRow("no list") << QByteArray(R"({"name": "a", "layers": {}})") << "Expected JSON array";
        QTest::newRow("no object") << QByteArray(R"([])") << "Expected root JSON object";
    }

    void requiredProperties() {
        QFETCH(QByteArray, json);
        QFETCH(QString, error);
        QTemporaryFile file;
        QVERIFY(file.open());
        file.write(json);
        file.flush();
        Layout layout;
        QString message;
        QVERIFY(!ConfigLoader::loadLayout(file.fileName(), layout, &message));
        QVERIFY2(message.contains(error), qPrintable(message));
    }

    void parsesElementCoords_data() {
        QTest::addColumn<QByteArray>("coords");
        QTest::addColumn<bool>("valid");
        QTest::addColumn<int>("count");

        QTest::newRow("empty") << QByteArray("[]") << true << 0;
        QTest::newRow("points") << QByteArray(R"([{"x":-21,"y":-18},{"x":0,"y":21}])") << true << 2;
        QTest::newRow("not a list") << QByteArray(R"({"x":0,"y":0})") << false << 0;
        QTest::newRow("not an object") << QByteArray("[1]") << false << 0;
        QTest::newRow("missing y") << QByteArray(R"([{"x":0}])") << false << 0;
        QTest::newRow("not a number") << QByteArray(R"([{"x":0,"y":"abc"}])") << false << 0;
    }

    void parsesElementCoords() {
        QFETCH(QByteArray, coords);
        QFETCH(bool, valid);
        QFETCH(int, count);

        QTemporaryFile tmp;
        QVERIFY(tmp.open());
        tmp.write(
            R"({"name":"T","layers":[{"name":"L","itemgraphs":[{"elements":[{"type":"polygon","coords":)" + coords +
            "}]}]}]}");
        tmp.flush();

        Layout layout;
        QString err;
        QCOMPARE(ConfigLoader::loadLayout(tmp.fileName(), layout, &err), valid);
        QCOMPARE(err.isEmpty(), valid);
        if (!valid) return;

        const QVector<Point2i> &points = layout.getLayers()[0].getItemgraphs()[0].getElements()[0]->getCoords();
        QCOMPARE(points.size(), count);
        if (count) {
            QVERIFY(points[0] == (Point2i{-21, -18}));
            QVERIFY(points[1] == (Point2i{0, 21}));
        }
    }

    /** The settings are known even if Navit is built without NAVIT_ENABLE_TRAFFIC */
    void parsesTraffic() {
        const auto load = [](const QByteArray &traffic, NavitConfig &config, QString &error) {
            QTemporaryFile file;
            if (!file.open()) return false;
            file.write("{\"zoom\":256,\"vehicle_tracking\":1,\"orientation\":-1,\"traffic\":" + traffic + "}");
            file.flush();
            return ConfigLoader::loadNavit(file.fileName(), config, &error);
        };
        QString error;
        NavitConfig valid, invalid;
        QVERIFY2(
            load(R"([{"type":"mock","data":"a.json"},{"type":"other","enabled":false}])", valid, error),
            qPrintable(error));
        QCOMPARE(valid.traffic.size(), 2);
        QCOMPARE(valid.traffic[0].type, "mock");
        QCOMPARE(valid.traffic[0].data, "a.json");
        QVERIFY(valid.traffic[0].enabled);
        QVERIFY(!valid.traffic[1].enabled);
        QVERIFY(!load(R"([{"data":"a.json"}])", invalid, error));
    }

    void parsesSpeedWarning_data() {
        QTest::addColumn<QByteArray>("json");
        QTest::addColumn<QString>("message"); /**< Of the value that can't be used */
        QTest::addColumn<double>("tolerance");
        QTest::addColumn<double>("minimum");
        QTest::addColumn<bool>("sound");
        QTest::addColumn<bool>("imperial");

        QTest::newRow("default") << QByteArray() << "" << 5.0 << 3.0 << false << false;
        QTest::newRow("empty") << QByteArray(R"(,"speed_warning":{})") << "" << 5.0 << 3.0 << false << false;
        QTest::newRow("all") << QByteArray(
                                    R"(,"imperial":1,"speed_warning":{"tolerance":7.5,"minimum":0,"sound":true})")
                             << "" << 7.5 << 0.0 << true << true;
        QTest::newRow("negative tolerance") << QByteArray(R"(,"speed_warning":{"tolerance":-1,"minimum":8})")
                                            << "tolerance" << 5.0 << 8.0 << false << false;
        QTest::newRow("too much") << QByteArray(R"(,"speed_warning":{"tolerance":10,"minimum":51})") << "minimum"
                                  << 10.0 << 3.0 << false << false;
    }

    void parsesSpeedWarning() {
        QFETCH(QByteArray, json);
        QFETCH(QString, message);
        QTemporaryFile file;
        QVERIFY(file.open());
        file.write("{\"zoom\":256,\"vehicle_tracking\":1,\"orientation\":-1" + json + "}");
        file.flush();
        NavitConfig config;
        QString error;
        QVERIFY2(ConfigLoader::loadNavit(file.fileName(), config, &error), qPrintable(error));
        if (!message.isEmpty())
            QTest::ignoreMessage(
                QtWarningMsg, QRegularExpression("The " + message + " of the speed warning has to be from 0"));
        const NavitSpeedWarningConfig warning = config.getSpeedWarning();
        QTEST(warning.tolerance, "tolerance");
        QTEST(warning.minimum, "minimum");
        QTEST(warning.sound, "sound");
        QTEST(config.imperial, "imperial");
    }

    void parsesAlerts() {
        const auto load = [](const QByteArray &json, NavitConfig &config) {
            QTemporaryFile file;
            if (!file.open()) return false;
            file.write("{\"zoom\":256,\"vehicle_tracking\":1,\"orientation\":-1" + json + "}");
            file.flush();
            QString error;
            return ConfigLoader::loadNavit(file.fileName(), config, &error);
        };
        NavitConfig without, some;
        QVERIFY(load("", without));
        QVERIFY(without.alerts.settings == AlertSettings());
        QVERIFY(!without.alerts.settings.speedCameras);
        QVERIFY(load(R"(,"alerts":{"schools":false,"speed_cameras":true,"voice":false})", some));
        QVERIFY((some.alerts.settings == AlertSettings{.speedCameras = true, .schools = false, .voice = false}));

        /* the file that everybody gets has the same defaults, and each of them can be seen there */
        QFile file(NAVIT_TEST_CONFIG_DIR "/navit.json");
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QJsonObject alerts = QJsonDocument::fromJson(file.readAll()).object()["alerts"].toObject();
        QCOMPARE(alerts.size(), 5);
        QCOMPARE(alerts["speed_cameras"], QJsonValue(false));
        for (const char *name : {"level_crossings", "sharp_bends", "schools", "voice"})
            QCOMPARE(alerts[name], QJsonValue(true));
    }

    void parsesAnnounceTimes_data() {
        QTest::addColumn<QByteArray>("json");
        QTest::addColumn<QString>("message"); /**< About a value that can't be used */
        QTest::addColumn<AnnounceTimes>("times");
        const AnnounceTimes defaults;
        const QString order = "The times of the announcements", combine = "The time between maneuvers";
        QTest::newRow("default") << QByteArray() << QString() << defaults;
        QTest::newRow("one") << QByteArray(R"("level2":40)") << QString()
                             << AnnounceTimes{.level0 = 3, .level1 = 10, .level2 = 40, .combine = 8};
        QTest::newRow("all") << QByteArray(R"("level0":2.5,"level1":15,"level2":40,"combine":0)") << QString()
                             << AnnounceTimes{.level0 = 2.5, .level1 = 15, .level2 = 40, .combine = 0};
        QTest::newRow("only distances") << QByteArray(R"("level0":0,"level1":0,"level2":0)") << QString()
                                        << AnnounceTimes{.level0 = 0, .level1 = 0, .level2 = 0, .combine = 8};
        QTest::newRow("negative") << QByteArray(R"("level1":-1,"combine":5)") << order
                                  << AnnounceTimes{.level0 = 3, .level1 = 10, .level2 = 25, .combine = 5};
        QTest::newRow("too long") << QByteArray(R"("level2":181)") << order << defaults;
        QTest::newRow("wrong order") << QByteArray(R"("level1":30)") << order << defaults;
        QTest::newRow("too far away") << QByteArray(R"("combine":21)") << combine << defaults;
    }

    void parsesAnnounceTimes() {
        QFETCH(QByteArray, json);
        QFETCH(QString, message);
        QTemporaryFile file;
        QVERIFY(file.open());
        file.write(
            R"({"zoom":256,"vehicle_tracking":1,"orientation":-1,"navigation":{"announce_times":{)" + json + "}}}");
        file.flush();
        NavitConfig config;
        QString error;
        QVERIFY2(ConfigLoader::loadNavit(file.fileName(), config, &error), qPrintable(error));
        if (!message.isEmpty()) QTest::ignoreMessage(QtWarningMsg, QRegularExpression(message));
        QTEST(config.navigation.getAnnounceTimes(), "times");
    }

    void parsesDrivingRestrictions_data() {
        QTest::addColumn<QByteArray>("json");
        QTest::addColumn<bool>("is_valid");
        QTest::addColumn<bool>("enabled");
        QTest::addColumn<double>("speed");
        QTest::addColumn<bool>("passenger_override");

        QTest::newRow("default") << QByteArray() << true << true << 8.0 << true;
        QTest::newRow("empty") << QByteArray("{}") << true << true << 8.0 << true;
        QTest::newRow("all") << QByteArray(R"({"enabled":true,"speed":12.5,"passenger_override":false})") << true
                             << true << 12.5 << false;
        QTest::newRow("off") << QByteArray(R"({"enabled":false})") << true << false << 8.0 << true;
        QTest::newRow("lowest") << QByteArray(R"({"speed":5})") << true << true << 5.0 << true;
        QTest::newRow("highest") << QByteArray(R"({"speed":30})") << true << true << 30.0 << true;
        /* it isn't switched off by accident */
        QTest::newRow("too low") << QByteArray(R"({"speed":0,"passenger_override":false})") << false << true << 8.0
                                 << false;
        QTest::newRow("negative") << QByteArray(R"({"speed":-8})") << false << true << 8.0 << true;
        QTest::newRow("too high") << QByteArray(R"({"speed":300})") << false << true << 8.0 << true;
    }
    void parsesDrivingRestrictions() {
        QFETCH(QByteArray, json);
        QFETCH(bool, is_valid);
        QTemporaryFile file;
        QVERIFY(file.open());
        if (!json.isEmpty()) json.prepend(",\"driving_restrictions\":");
        file.write("{\"zoom\":256,\"vehicle_tracking\":1,\"orientation\":-1" + json + "}");
        file.flush();
        NavitConfig config;
        QString error;
        QVERIFY2(ConfigLoader::loadNavit(file.fileName(), config, &error), qPrintable(error));
        if (!is_valid)
            QTest::ignoreMessage(QtWarningMsg, QRegularExpression("driving restrictions has to be from 5 to 30 km/h"));
        const NavitDrivingRestrictionsConfig restrictions = config.getDrivingRestrictions();
        QTEST(restrictions.enabled, "enabled");
        QTEST(restrictions.speed, "speed");
        QTEST(restrictions.passenger_override, "passenger_override");
    }

    void parsesOnScreenKeyboard_data() {
        QTest::addColumn<QByteArray>("json");
        QTest::addColumn<QString>("setting");
        QTest::addColumn<QString>("layout");
        QTest::addColumn<bool>("is_valid");
        QTest::newRow("default") << QByteArray() << "auto" << "auto" << true;
        QTest::newRow("on") << QByteArray(R"(,"on_screen_keyboard":"on","keyboard_layout":"qwertz")") << "on"
                            << "qwertz" << true;
        QTest::newRow("off") << QByteArray(R"(,"on_screen_keyboard":"off")") << "off" << "auto" << true;
        QTest::newRow("unknown") << QByteArray(R"(,"on_screen_keyboard":"maybe")") << "auto" << "auto" << false;
    }
    void parsesOnScreenKeyboard() {
        QFETCH(QByteArray, json);
        QFETCH(bool, is_valid);
        QTemporaryFile file;
        QVERIFY(file.open());
        file.write("{\"zoom\":256,\"vehicle_tracking\":1,\"orientation\":-1" + json + "}");
        file.flush();
        NavitConfig config;
        QString error;
        QVERIFY2(ConfigLoader::loadNavit(file.fileName(), config, &error), qPrintable(error));
        if (!is_valid)
            QTest::ignoreMessage(QtWarningMsg, QRegularExpression("on_screen_keyboard has to be auto, on or off"));
        QTEST(config.getOnScreenKeyboard(), "setting");
        QTEST(config.keyboard_layout, "layout");
    }

    void parsesCenterTimeout_data() {
        QTest::addColumn<QByteArray>("json");
        QTest::addColumn<int>("seconds");
        QTest::addColumn<bool>("is_valid");
        QTest::newRow("default") << QByteArray() << 10 << true;
        QTest::newRow("never") << QByteArray(R"(,"center_timeout":0)") << 0 << true;
        QTest::newRow("a minute") << QByteArray(R"(,"center_timeout":60)") << 60 << true;
        QTest::newRow("negative") << QByteArray(R"(,"center_timeout":-1)") << 10 << false;
        QTest::newRow("too much") << QByteArray(R"(,"center_timeout":3601)") << 10 << false;
    }
    void parsesCenterTimeout() {
        QFETCH(QByteArray, json);
        QFETCH(bool, is_valid);
        QTemporaryFile file;
        QVERIFY(file.open());
        file.write("{\"zoom\":256,\"vehicle_tracking\":1,\"orientation\":-1" + json + "}");
        file.flush();
        NavitConfig config;
        QString error;
        QVERIFY2(ConfigLoader::loadNavit(file.fileName(), config, &error), qPrintable(error));
        if (!is_valid)
            QTest::ignoreMessage(QtWarningMsg, QRegularExpression("center_timeout has to be from 0 to 3600"));
        QTEST(config.getCenterTimeout(), "seconds");
    }

    void parsesPerformance_data() {
        QTest::addColumn<QByteArray>("json");
        QTest::addColumn<std::optional<PerformancePreset>>("preset");
        QTest::addColumn<PerformanceValues>("values");
        QTest::addColumn<QString>("warning");

        /* always the ones of "medium", with what the file has instead */
        const PerformanceValues medium = performance_values(PerformancePreset::Medium);
        const auto add = [&](const char *name, const QByteArray &json, auto change, const QString &warning = {}) {
            PerformanceValues values = medium;
            change(values);
            QTest::newRow(name) << json << std::optional(PerformancePreset::Medium) << values << warning;
        };
        const auto nothing = [](PerformanceValues &) {};
        const std::optional<PerformancePreset> automatic;
        QTest::newRow("no section") << QByteArray() << automatic << medium << QString();
        QTest::newRow("empty section") << QByteArray(R"({})") << automatic << medium << QString();
        QTest::newRow("auto") << QByteArray(R"({"preset":"auto"})") << automatic << medium << QString();
        QTest::newRow("unknown preset") << QByteArray(R"({"preset":"best"})") << automatic << medium
                                        << "has to be auto, low, medium or high";
        QTest::newRow("low") << QByteArray(R"({"preset":"low"})") << std::optional(PerformancePreset::Low) << medium
                             << QString();
        add("medium", R"({"preset":"medium"})", nothing);
        add("one value", R"({"preset":"medium","tiles":60})", [](PerformanceValues &values) { values.tiles = 60; });
        add("all values",
            R"({"preset":"medium","map_cache_mb":4,"tiles":32,"tile_memory_mb":50,"tile_threads":3,"uploads":5,
                "samples":4,"labels":10,"fade_ms":100,"pictures_per_second":20,"touch_pictures_per_second":25,
                "smallest_step":0.5,"buildings":false})",
            [](PerformanceValues &values) {
                values = {
                    .map_cache_mb = 4,
                    .tiles = 32,
                    .tile_memory_mb = 50,
                    .tile_threads = 3,
                    .uploads = 5,
                    .samples = 4,
                    .labels = 10,
                    .fade_ms = 100,
                    .pictures_per_second = 20,
                    .touch_pictures_per_second = 25,
                    .smallest_step = 0.5,
                    .buildings = false};
            });
        add("lowest values", R"({"preset":"medium","pictures_per_second":0,"labels":0,"smallest_step":0})",
            [](PerformanceValues &values) { values.pictures_per_second = values.labels = values.smallest_step = 0; });
        /* there is nothing between them in the graphics hardware */
        add("samples", R"({"preset":"medium","samples":7})", [](PerformanceValues &values) { values.samples = 4; });
        add("too small", R"({"preset":"medium","map_cache_mb":0})", nothing, "map_cache_mb .* from 1 to 1024, not 0");
        add("too large", R"({"preset":"medium","tiles":100000})", nothing, "tiles .* from 16 to 1024, not 100000");
        add("negative", R"({"preset":"medium","pictures_per_second":-30})", nothing, "from 0 to 240, not -30");
        add("too large step", R"({"preset":"medium","smallest_step":3})", nothing, "from 0 to 1, not 3");
        add(
            "no number", R"({"preset":"medium","tiles":"many","labels":7})",
            [](PerformanceValues &values) { values.labels = 7; }, "a value can't be used");
    }

    void parsesPerformance() {
        QFETCH(QByteArray, json);
        QTemporaryFile file;
        QVERIFY(file.open());
        file.write("{\"zoom\":256,\"vehicle_tracking\":1,\"orientation\":-1");
        if (!json.isEmpty()) file.write(",\"performance\":" + json);
        file.write("}");
        file.flush();
        if (QFETCH(QString, warning); !warning.isEmpty())
            QTest::ignoreMessage(QtWarningMsg, QRegularExpression(warning));
        NavitConfig config;
        QString error;
        QVERIFY2(ConfigLoader::loadNavit(file.fileName(), config, &error), qPrintable(error));
        config.performance.check();
        QFETCH(std::optional<PerformancePreset>, preset);
        QVERIFY(config.performance.getPreset() == preset);
        QFETCH(PerformanceValues, values);
        QVERIFY(config.performance.values(PerformancePreset::Medium) == values);
    }

    void parsesCluster_data() {
        QTest::addColumn<QByteArray>("json");
        QTest::addColumn<QString>("warning"); /**< Empty if everything is right */
        QTest::addColumn<QString>("show");
        QTest::addColumn<QSize>("size");
        QTest::addColumn<int>("margin");

        const QSize usual(800, 480);
        QTest::newRow("default") << QByteArray() << QString() << "off" << usual << 0;
        QTest::newRow("screen") << QByteArray(R"("show":"screen","screen":"DP-2")") << QString() << "screen" << usual
                                << 0;
        QTest::newRow("window") << QByteArray(R"("show":"window","width":480,"height":480,"margin":15)") << QString()
                                << "window" << QSize(480, 480) << 15;
        QTest::newRow("split") << QByteArray(R"("show":"split","side":"right")") << QString() << "split" << usual << 0;
        QTest::newRow("unknown") << QByteArray(R"("show":"yes")") << "show has to be" << "off" << usual << 0;
        QTest::newRow("no screen") << QByteArray(R"("show":"screen")") << "screen needs the name or the number" << "off"
                                   << usual << 0;
        QTest::newRow("side") << QByteArray(R"("show":"split","side":"top")") << "side has to be" << "split" << usual
                              << 0;
        QTest::newRow("width") << QByteArray(R"("show":"window","width":0)") << "width has to be" << "window" << usual
                               << 0;
        QTest::newRow("height") << QByteArray(R"("show":"window","height":-480)") << "height has to be" << "window"
                                << usual << 0;
        QTest::newRow("margin") << QByteArray(R"("show":"window","margin":50)") << "margin has to be" << "window"
                                << usual << 0;
    }

    void parsesCluster() {
        QFETCH(QByteArray, json);
        QFETCH(QString, warning);
        QTemporaryFile file;
        QVERIFY(file.open());
        file.write(R"({"zoom":256,"vehicle_tracking":1,"orientation":-1,"cluster":{)" + json + "}}");
        file.flush();
        NavitConfig config;
        QString error;
        QVERIFY2(ConfigLoader::loadNavit(file.fileName(), config, &error), qPrintable(error));
        if (!warning.isEmpty()) QTest::ignoreMessage(QtWarningMsg, QRegularExpression(warning));
        const NavitClusterConfig cluster = config.getCluster();
        QTEST(cluster.show, "show");
        QTEST(QSize(cluster.width, cluster.height), "size");
        QTEST(cluster.margin, "margin");
        QVERIFY(cluster.side == "left" || cluster.side == "right");
    }

    void parsesMapManager() {
        QTemporaryFile file;
        QVERIFY(file.open());
        file.write(
            "{\"zoom\":256,\"vehicle_tracking\":1,\"orientation\":-1,\"map_manager\":"
            "{\"catalog\":\"https://example.org/catalog.json\",\"folder\":\"/media/card/maps\","
            "\"check_updates\":true,\"wifi_only\":false}}");
        file.flush();
        NavitConfig config;
        QString error;
        QVERIFY2(ConfigLoader::loadNavit(file.fileName(), config, &error), qPrintable(error));
        QCOMPARE(config.map_manager.catalog, "https://example.org/catalog.json");
        QCOMPARE(config.map_manager.folder, "/media/card/maps");
        QVERIFY(config.map_manager.check_updates);
        QVERIFY(!config.map_manager.wifi_only);
    }

    /** Nobody but a developer sees what is only for them */
    void parsesDeveloper() {
        NavitConfig config;
        QString error;
        QVERIFY2(
            ConfigLoader::loadNavit(QStringLiteral(NAVIT_TEST_CONFIG_DIR "/navit.json"), config, &error),
            qPrintable(error));
        QVERIFY(!config.developer);

        QTemporaryFile file;
        QVERIFY(file.open());
        file.write(R"({"zoom":256,"vehicle_tracking":1,"orientation":-1,"developer":true})");
        file.flush();
        QVERIFY2(ConfigLoader::loadNavit(file.fileName(), config, &error), qPrintable(error));
        QVERIFY(config.developer);
    }

    void parsesRouteOptions() {
        const auto load = [](const QByteArray &route, NavitConfig &config) {
            QTemporaryFile file;
            if (!file.open()) return false;
            file.write("{\"zoom\":256,\"vehicle_tracking\":1,\"orientation\":-1,\"route\":" + route + "}");
            file.flush();
            return ConfigLoader::loadNavit(file.fileName(), config);
        };
        NavitConfig defaults, avoiding, unknown, none, many;
        QVERIFY(load(R"({"destination_distance": 50})", defaults));
        QCOMPARE(defaults.route.getOptions(), RouteOptions());
        QCOMPARE(defaults.route.getAlternatives(), 2);
        QVERIFY(load(R"({"avoid": "tolls, unpaved"})", avoiding));
        QCOMPARE(avoiding.route.getOptions().avoid, RoadKind::Toll | RoadKind::Unpaved);
        QVERIFY(load(R"({"avoid": "bumps,ferries"})", unknown));
        QTest::ignoreMessage(QtWarningMsg, "Routes can't avoid \"bumps\"");
        QCOMPARE(unknown.route.getOptions().avoid, RoadKinds(RoadKind::Ferry));
        QVERIFY(load(R"({"alternatives": 0})", none));
        QCOMPARE(none.route.getAlternatives(), 0);
        QVERIFY(load(R"({"alternatives": 7})", many));
        QTest::ignoreMessage(QtWarningMsg, "There can't be 7 alternatives, using 2");
        QCOMPARE(many.route.getAlternatives(), 2);
    }

    void parsesCoordGeo() {
        QTemporaryFile tmp;
        QVERIFY(tmp.open());
        tmp.write("{\"center\":\"48.137,11.575\",\"zoom\":256,\"vehicle_tracking\":1,\"orientation\":-1}");
        tmp.flush();

        NavitConfig cfg;
        QString err;
        QVERIFY2(ConfigLoader::loadNavit(tmp.fileName(), cfg, &err), qPrintable(err));
        QVERIFY(qAbs(cfg.center.lat - 48.137) < 0.01);
        QVERIFY(qAbs(cfg.center.lng - 11.575) < 0.01);
    }
};

QTEST_GUILESS_MAIN(TestConfigLoader)
#include "testConfigLoader.moc"
