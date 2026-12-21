#include <QJsonDocument>
#include <QTemporaryFile>
#include <QRegularExpression>
#include <QTest>
#include <QVariantMap>

#include <config_loader.h>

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
        QVERIFY(!cfg.plugins.isEmpty());
        QVERIFY(!cfg.default_layout.isEmpty());
        // "center": "5150 N 75 W" -> ~51.8333 N, -1.25 W
        QVERIFY(qAbs(cfg.center.lat - 51.8333) < 0.05);
        QVERIFY(qAbs(cfg.center.lng - (-1.25)) < 0.05);
    }

    void loadsValidModernLayoutAndRange() {
        const QString path = QStringLiteral(NAVIT_TEST_CONFIG_DIR "/navit_layout_car_modern.json");
        Layout layout;
        QString err;
        QVERIFY2(ConfigLoader::loadLayout(path, layout, &err), qPrintable(err));
        QVERIFY(!layout.getCursors().isEmpty());
        QVERIFY(layout.getCursors()[0]->getItemgra().size() >= 2);

        LayoutRange *sr = layout.getCursors()[0]->getItemgra()[1]->getSpeedRange();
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
        for (LayoutLayer *layer : layout.getLayers()) {
            if (!layer->getActive()) disabled << layer->getName();
        }
        QCOMPARE(disabled, QStringList{"Unknown"});
    }

    void selectsRenderer_data() {
        QTest::addColumn<QString>("configured");
        QTest::addColumn<QByteArray>("environment");
        QTest::addColumn<QString>("expected");

        QTest::newRow("default") << QString() << QByteArray() << "cpu";
        QTest::newRow("cpu") << "cpu" << QByteArray() << "cpu";
        QTest::newRow("quick3d") << "quick3d" << QByteArray() << "quick3d";
        QTest::newRow("unknown") << "opengl" << QByteArray() << "cpu";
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
                QCOMPARE(layout.getLayers()[0]->getItemgraphs().size(), 1);
                LayoutRange *r = layout.getLayers()[0]->getItemgraphs()[0]->getOrder();
                QCOMPARE(r->getMin(), tc.expectedMin);
                QCOMPARE(r->getMax(), tc.expectedMax);
            }
            else {
                QVERIFY(!err.isEmpty());
            }
        }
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

        const QVector<Point2i> &points = layout.getLayers()[0]->getItemgraphs()[0]->getElements()[0]->getCoords();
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
        QCOMPARE(valid.traffic[0]->type, "mock");
        QCOMPARE(valid.traffic[0]->data, "a.json");
        QVERIFY(valid.traffic[0]->enabled);
        QVERIFY(!valid.traffic[1]->enabled);
        QVERIFY(!load(R"([{"data":"a.json"}])", invalid, error));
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
