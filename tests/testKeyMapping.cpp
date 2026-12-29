/**
 * @file
 * @brief Which key does what, see testKeys.cpp for the user interface
 */

#include <QRegularExpression>
#include <QTemporaryFile>
#include <QTest>

#include "config_loader.h"
#include "graphics/gui/keymapping.h"

class TestKeyMapping : public QObject {
    Q_OBJECT

    static KeyMapping load(const QByteArray &keys) {
        QTemporaryFile file;
        if (!file.open()) return KeyMapping();
        file.write(R"({"zoom":256,"vehicle_tracking":1,"orientation":-1,"keys":)" + keys + "}");
        file.flush();
        NavitConfig config;
        QString error;
        if (!ConfigLoader::loadNavit(file.fileName(), config, &error)) qFatal("%s", qPrintable(error));
        return KeyMapping(config.keys);
    }

   private slots:
    void hasDefaults() {
        const KeyMapping keys;
        QCOMPARE(keys.action(Qt::Key_Tab), KeyAction::TurnRight);
        QCOMPARE(keys.action(Qt::Key_Backtab), KeyAction::TurnLeft);
        QCOMPARE(keys.action(Qt::Key_Down), KeyAction::Down);
        QCOMPARE(keys.action(Qt::Key_Select), KeyAction::Press);
        QCOMPARE(keys.action(Qt::Key_Enter), KeyAction::Press);
        QCOMPARE(keys.action(Qt::Key_Back), KeyAction::Back);
        QCOMPARE(keys.action(Qt::Key_Menu), KeyAction::Menu);
        QCOMPARE(keys.action(Qt::Key_Minus), KeyAction::ZoomOut);
        /* these are for the radio */
        for (const Qt::Key key : {Qt::Key_VolumeUp, Qt::Key_VolumeDown, Qt::Key_VolumeMute, Qt::Key_MediaPlay})
            QCOMPARE(keys.action(key), KeyAction::None);
        QVERIFY(!keys.wheelTurns());
    }

    /** The other ones stay as they are */
    void canBeChanged() {
        const KeyMapping keys =
            load(R"({"wheel":"turn","actions":{"F1":"menu","F2":"ZoomIn","Tab":"none","VolumeUp":"turnRight"}})");
        QCOMPARE(keys.action(Qt::Key_F1), KeyAction::Menu);
        QCOMPARE(keys.action(Qt::Key_F2), KeyAction::ZoomIn);
        QCOMPARE(keys.action(Qt::Key_Tab), KeyAction::None);
        QCOMPARE(keys.action(Qt::Key_VolumeUp), KeyAction::TurnRight);
        QCOMPARE(keys.action(Qt::Key_Return), KeyAction::Press);
        /* these are never typed */
        QVERIFY(keys.isOwn(Qt::Key_F1) && keys.isOwn(Qt::Key_VolumeUp));
        QVERIFY(!keys.isOwn(Qt::Key_Tab) && !keys.isOwn(Qt::Key_Return));
        QVERIFY(keys.wheelTurns());
    }

    /** One line for each wrong entry, and the rest works */
    void ignoresWrongEntries() {
        QTest::failOnWarning(QRegularExpression("."));
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("There is no key with the name.*NoSuchKey"));
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("\"F3\" can't do \"jump\", only: none, turnLeft"));
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("\"F4\" can't do \"\", only"));
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("wheel has to be auto or turn"));
        const KeyMapping keys =
            load(R"({"wheel":"round","actions":{"NoSuchKey":"menu","F3":"jump","F4":["menu"],"F5":"back"}})");
        QCOMPARE(keys.action(Qt::Key_F3), KeyAction::None);
        QCOMPARE(keys.action(Qt::Key_F4), KeyAction::None);
        QCOMPARE(keys.action(Qt::Key_F5), KeyAction::Back);
        QCOMPARE(keys.action(Qt::Key_Up), KeyAction::Up);
        QVERIFY(!keys.wheelTurns());
    }

    /** The file that comes with Navit has no wrong entries */
    void usesTheShippedFile() {
        QTest::failOnWarning(QRegularExpression("keys: "));
        NavitConfig config;
        QString error;
        QVERIFY2(ConfigLoader::loadNavit(NAVIT_TEST_CONFIG_DIR "/navit.json", config, &error), qPrintable(error));
        QCOMPARE(KeyMapping(config.keys).action(Qt::Key_Return), KeyAction::Press);
    }
};

QTEST_GUILESS_MAIN(TestKeyMapping)
#include "testKeyMapping.moc"
