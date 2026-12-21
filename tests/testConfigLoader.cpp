#include <QJsonDocument>
#include <QTemporaryFile>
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
