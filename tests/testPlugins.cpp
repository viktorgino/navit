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
#include "core/plugin_registry.h"
#include "runtime_paths.h"

extern "C" {
#include "attr.h"
#include "map.h"
#include "plugin.h"
}

#if defined(Q_OS_WIN)
#define SUFFIX ".dll"
#elif defined(Q_OS_DARWIN)
#define SUFFIX ".dylib"
#else
#define SUFFIX ".so"
#endif

static int s_opened = 0;

static void destroy_test_map(struct map_priv *) { s_opened--; }

static struct map_priv *new_test_map(struct map_methods *meth, struct attr **, struct callback_list *) {
    meth->map_destroy = destroy_test_map;
    s_opened++;
    return reinterpret_cast<struct map_priv *>(&s_opened);
}

class TestPlugins : public QObject {
    Q_OBJECT

    QTemporaryDir m_dir;

    /** Get the name of a file relative to the folder of the test */
    QStringList relative(const QStringList &files) const {
        QStringList ret;
        for (const QString &file : files) ret << QDir(m_dir.path()).relativeFilePath(file);
        return ret;
    }

    static struct map *open_map(const char *type) {
        struct attr type_attr, data_attr;
        type_attr.type = attr_type;
        type_attr.u.str = const_cast<char *>(type);
        data_attr.type = attr_data;
        data_attr.u.str = const_cast<char *>("does_not_exist");
        struct attr *attrs[] = {&type_attr, &data_attr, nullptr};
        return map_new(nullptr, attrs);
    }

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
        QVERIFY(types.contains("binfile") && types.contains("textfile"));
#else
        QCOMPARE(types, QStringList());
#endif
    }

    void loadsThePluginsOfTheConfiguration() {
        NavitConfig config;
        QString error;
        QVERIFY2(ConfigLoader::loadNavit(NAVIT_TEST_CONFIG_DIR "/navit.json", config, &error), qPrintable(error));
        PluginRegistry &registry = PluginRegistry::instance();
        for (const NavitPluginConfig *plugin : std::as_const(config.plugins))
            QVERIFY2(registry.add(plugin->path), qPrintable(plugin->path));

        QVERIFY(registry.find<NavitGraphicsFactory>("qt"));
        QVERIFY(registry.find<NavitVehicleFactory>("Demo"));
        QVERIFY(!registry.find<NavitVehicleFactory>("binfile"));
        QVERIFY(!registry.find<NavitMapFactory>("demo"));
        NavitMapFactory *factory = registry.find<NavitMapFactory>("textfile");
        QVERIFY(factory);

        /* adding a plugin twice doesn't change anything */
        const QStringList types = registry.types<NavitMapFactory>();
        QCOMPARE(types.size(), 2);
        QVERIFY(registry.add("map_textfile"));
        QCOMPARE(registry.types<NavitMapFactory>(), types);
        QCOMPARE(registry.find<NavitMapFactory>("textfile"), factory);

        struct map *map = open_map("textfile");
        QVERIFY(map);
        map_destroy(map);
        QVERIFY(!open_map("binfile")); /* there is no such file */
    }

    void coreProvidesMaps() {
        map_type_register("test", new_test_map);
        struct map *map = open_map("test");
        QVERIFY(map);
        QCOMPARE(s_opened, 1);
        map_destroy(map);
        QCOMPARE(s_opened, 0);
    }
};

int main(int argc, char **argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    TestPlugins test;
    return QTest::qExec(&test, argc, argv);
}

#include "testPlugins.moc"
