#include <QGuiApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

#include "NavitInterfaces.h"
#include "NavitMapPlugin.h"
#include "NavitSpeechPlugin.h"
#include "NavitTrafficPlugin.h"
#include "config_loader.h"
#include "core/map_set.h"
#include "core/plugin_registry.h"
#include "runtime_paths.h"

#if defined(Q_OS_WIN)
#define SUFFIX ".dll"
#elif defined(Q_OS_DARWIN)
#define SUFFIX ".dylib"
#else
#define SUFFIX ".so"
#endif

class TestPlugins : public QObject {
    Q_OBJECT

    QTemporaryDir m_dir;

    /** Get the name of a file relative to the folder of the test */
    QStringList relative(const QStringList &files) const {
        QStringList ret;
        for (const QString &file : files) ret << QDir(m_dir.path()).relativeFilePath(file);
        return ret;
    }

    static Map open_map(const char *type) { return Map::open({type, "does_not_exist"}); }

   private slots:
    void initTestCase() {
        QVERIFY(m_dir.isValid());
        const QDir dir(m_dir.path());
        for (const char *name :
             {"map_one" SUFFIX, "libmap_two" SUFFIX, "map/libmap_three" SUFFIX, "navit/map/four/libmap_four" SUFFIX,
              "navit/speech/five/libspeech_five" SUFFIX, "navit/map/readme.txt", "[odd]/libmap_six" SUFFIX}) {
            QVERIFY(dir.mkpath(QFileInfo(QString(name)).path()));
            QFile file(dir.filePath(name));
            QVERIFY(file.open(QIODevice::WriteOnly));
        }
        QVERIFY(QDir::setCurrent(m_dir.path()));
    }
    void cleanupTestCase() { QDir::setCurrent(QDir::tempPath()); }

    void findsLibraries_data() {
        QTest::addColumn<QString>("path");
        QTest::addColumn<QStringList>("files");
        const auto add = [](const char *path, const QStringList &files) { QTest::newRow(path) << path << files; };
        add("map_one", {"map_one" SUFFIX});
        add("map_two", {"libmap_two" SUFFIX});
        add("map_three", {"map/libmap_three" SUFFIX});
        add("map_four", {"navit/map/four/libmap_four" SUFFIX});
        add("map_none", {});
        add("libmap_two" SUFFIX, {"libmap_two" SUFFIX});
        add("map/libmap_three", {"map/libmap_three" SUFFIX});
        add("navit/*/*/lib*" SUFFIX, {"navit/map/four/libmap_four" SUFFIX, "navit/speech/five/libspeech_five" SUFFIX});
        add("navit/s*/five/*", {"navit/speech/five/libspeech_five" SUFFIX});
        add("$NAVIT_TEST_DIR/*map_*", {"libmap_two" SUFFIX, "map_one" SUFFIX});
        add("${NAVIT_TEST_DIR}/map/libmap_three" SUFFIX, {"map/libmap_three" SUFFIX});
        add("$NAVIT_TEST_DIR/[odd]/libmap_six", {"[odd]/libmap_six" SUFFIX});
        add("$NAVIT_TEST_NOT_SET/map_one" SUFFIX, {});
        add("navit/map/readme.txt", {});
        add("", {});
    }

    void findsLibraries() {
        QFETCH(QString, path);
        QFETCH(QStringList, files);
        qputenv("NAVIT_TEST_DIR", m_dir.path().toLocal8Bit());
        QCOMPARE(relative(NavitPaths::findPlugins(path)), files);
    }

    void unknownPluginsAreNotAdded() {
        PluginRegistry &registry = PluginRegistry::instance();
        QVERIFY(!registry.add("map_none"));
        QVERIFY(!registry.add("map_one")); /* it is empty */
        QVERIFY(!registry.find<NavitMapFactory>("one"));
        QVERIFY(!registry.find<NavitTrafficFactory>("dummy"));
        QVERIFY(!registry.find<NavitSpeechFactory>("espeak"));
        QVERIFY(!open_map("one"));
    }

    void staticPluginsAreKnown() {
        const QStringList types = PluginRegistry::instance().types<NavitMapFactory>();
#ifdef NAVIT_TEST_STATIC_PLUGINS
        QVERIFY(types.contains("binfile") && types.contains("pmtiles") && types.contains("textfile"));
#ifdef NAVIT_ENABLE_PACKAGE_SEARCH
        QVERIFY(types.contains("package_index"));
#endif
#else
        QCOMPARE(types, QStringList());
#endif
    }

    void loadsThePluginsOfTheConfiguration() {
        NavitConfig config;
        QString error;
        QVERIFY2(ConfigLoader::loadNavit(NAVIT_TEST_CONFIG_DIR "/navit.json", config, &error), qPrintable(error));
        PluginRegistry &registry = PluginRegistry::instance();
        for (const NavitPluginConfig &plugin : config.plugins) {
            /* only in builds with NAVIT_ENABLE_VALHALLA, which have test_street_driver for it */
            if (plugin.path == "routing_valhalla") continue;
#ifndef NAVIT_ENABLE_PACKAGE_SEARCH
            if (plugin.path == "map_package") continue;
#endif
            QVERIFY2(registry.add(plugin.path), qPrintable(plugin.path));
        }

        QVERIFY(registry.find<NavitGraphicsFactory>("qt"));
        QVERIFY(registry.find<NavitVehicleFactory>("Demo"));
        QVERIFY(!registry.find<NavitVehicleFactory>("binfile"));
        QVERIFY(!registry.find<NavitMapFactory>("demo"));
        NavitMapFactory *factory = registry.find<NavitMapFactory>("textfile");
        QVERIFY(factory);

        /* adding a plugin twice doesn't change anything */
        const QStringList types = registry.types<NavitMapFactory>();
#ifdef NAVIT_ENABLE_PACKAGE_SEARCH
        QCOMPARE(types.size(), 4);
        QVERIFY(types.contains("package_index"));
#else
        QCOMPARE(types.size(), 3);
#endif
        QVERIFY(registry.add("map_textfile"));
        QCOMPARE(registry.types<NavitMapFactory>(), types);
        QCOMPARE(registry.find<NavitMapFactory>("textfile"), factory);

        const Map map = open_map("textfile");
        QVERIFY(map);
        QCOMPARE(map.options().type, "textfile");
        QVERIFY(!open_map("binfile")); /* there is no such file */
    }
};

int main(int argc, char **argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    TestPlugins test;
    return QTest::qExec(&test, argc, argv);
}

#include "testPlugins.moc"
