#include <QDir>
#include <QHash>
#include <QPointF>
#include <QTemporaryDir>
#include <QTest>

#include <clocale>
#include <memory>
#include <optional>
#include <string>

#include "core/lru_cache.h"
#include "core/sun.h"
#include "runtime_paths.h"

#include "linguistics.h"

/**
 * The utilities that the core and the plugins share. The expected values are the results of the C code that they
 * replaced, unless there is another comment.
 */
class TestUtilities : public QObject {
    Q_OBJECT

   private slots:
    // ---- cache

    void cacheKeepsRecentlyUsed() {
        LruCache<int, QString> cache(3);
        for (int i = 0; i < 3; i++) cache.release(cache.insert(i, QString::number(i), 1));
        cache.release(cache.find(0));
        cache.release(cache.insert(3, "3", 1));
        QVERIFY(cache.contains(0));
        QVERIFY(!cache.contains(1));
        QVERIFY(cache.contains(2));
        QVERIFY(cache.contains(3));
        QCOMPARE(cache.cost(), 3u);
        QCOMPARE(cache.size(), 3u);
        QVERIFY(!cache.find(1));
        QCOMPARE(cache.hits(), 1u);
        QCOMPARE(cache.misses(), 1u);
    }

    void cacheKeepsUsedValues() {
        LruCache<int, QString> cache(2);
        auto *used = cache.insert(1, "used", 2);
        cache.release(cache.insert(2, "too much", 2));
        QVERIFY(cache.contains(1)); /* more than the capacity as long as it is in use */
        QCOMPARE(cache.cost(), 4u);
        QCOMPARE(used->value, "used");
        QCOMPARE(cache.find(1), used);
        QVERIFY(cache.release(used)); /* the second user is left */
        cache.set_capacity(0);
        QVERIFY(cache.contains(1));
        QVERIFY(!cache.contains(2));
        QVERIFY(!cache.release(used));
        cache.set_capacity(0);
        QCOMPARE(cache.size(), 0u);
        QCOMPARE(cache.cost(), 0u);
    }

    void cacheRemovesValues() {
        LruCache<int, std::shared_ptr<int>> cache(10);
        const auto value = std::make_shared<int>(1);
        cache.release(cache.insert(1, value, 1));
        cache.remove(1);
        QCOMPARE(value.use_count(), 1);
        cache.remove(1);

        auto *used = cache.insert(1, value, 1);
        cache.remove(1);
        QVERIFY(!cache.contains(1));
        QCOMPARE(cache.cost(), 0u);
        QCOMPARE(used->value, value); /* valid until it is released */
        auto *replaced = cache.insert(1, std::make_shared<int>(2), 1);
        QCOMPARE(*replaced->value, 2);
        cache.release(used);
        QCOMPARE(value.use_count(), 1);
        QVERIFY(cache.contains(1));
        cache.release(cache.insert(1, value, 5));
        QCOMPARE(cache.cost(), 5u);
        QCOMPARE(*replaced->value, 2);
        cache.release(replaced);
        QCOMPARE(cache.size(), 1u);
    }

    // ---- sun

    void sun_data() {
        QTest::addColumn<QDate>("date");
        QTest::addColumn<QPointF>("position");
        QTest::addColumn<int>("kind");
        QTest::addColumn<double>("rise");
        QTest::addColumn<double>("set");
        const int normal = int(SunTimes::Kind::normal), up = int(SunTimes::Kind::always_up);
        const QPointF london(-0.13, 51.5), norway(25, 71);
        QTest::newRow("London in summer") << QDate(2024, 6, 20) << london << normal << 3.045677524 << 21.028713114;
        QTest::newRow("London in winter") << QDate(2024, 12, 21) << london << normal << 7.486476846 << 16.474572762;
        QTest::newRow("London in 2036") << QDate(2036, 2, 29) << london << normal << 6.289934408 << 18.139849987;
        QTest::newRow("New Zealand") << QDate(2024, 6, 20) << QPointF(170, -45) << normal << -4.174388488
                                     << 5.561344873;
        QTest::newRow("Pacific") << QDate(2024, 6, 20) << QPointF(-170, 20) << normal << 16.342462174 << 30.384687832;
        QTest::newRow("Tokyo") << QDate(2025, 3, 20) << QPointF(139.7, 35.7) << normal << -3.616306041 << 9.239619157;
        QTest::newRow("Norway in 2000") << QDate(2000, 1, 1) << norway << normal << 8.934134748 << 11.841600227;
        QTest::newRow("Norway in summer") << QDate(2024, 6, 20) << norway << up << -1.638391575 << 22.361608425;
    }

    void sun() {
        QFETCH(QDate, date);
        QFETCH(QPointF, position);
        QFETCH(int, kind);
        QFETCH(double, rise);
        QFETCH(double, set);
        const SunTimes times = sun_times(date.year(), date.month(), date.day(), position.x(), position.y(), -5);
        QCOMPARE(int(times.kind), kind);
        QVERIFY2(qAbs(times.rise - rise) < 1e-6, qPrintable(QString::number(times.rise, 'f', 9)));
        QVERIFY2(qAbs(times.set - set) < 1e-6, qPrintable(QString::number(times.set, 'f', 9)));
    }

    /** Not calculated by the old code: the almanac has 3:43 and 20:21 UTC */
    void sunMatchesAlmanac() {
        const SunTimes times = sun_times(2024, 6, 20, -0.1278, 51.5074, -35.0 / 60);
        QVERIFY(qAbs(times.rise - (3 + 43 / 60.0)) < 2 / 60.0);
        QVERIFY(qAbs(times.set - (20 + 21 / 60.0)) < 2 / 60.0);
        QCOMPARE(int(sun_times(2024, 12, 21, 25, 80, -1).kind), int(SunTimes::Kind::always_down));
    }

    void sunIsUp() {
        const SunTimes europe{SunTimes::Kind::normal, 6, 20};
        QVERIFY(!europe.is_up(5.9));
        QVERIFY(europe.is_up(6));
        QVERIFY(europe.is_up(19.9));
        QVERIFY(!europe.is_up(20));
        QVERIFY(!europe.is_up(0));
        const SunTimes asia{SunTimes::Kind::normal, -4, 8}; /* rises at 20:00 of the day before */
        QVERIFY(asia.is_up(0));
        QVERIFY(asia.is_up(7));
        QVERIFY(!asia.is_up(9));
        QVERIFY(asia.is_up(21));
        const SunTimes america{SunTimes::Kind::normal, 14, 28}; /* sets at 4:00 of the next day */
        QVERIFY(america.is_up(3));
        QVERIFY(!america.is_up(5));
        QVERIFY(america.is_up(23));
    }

    // ---- text

    void casefold_data() {
        QTest::addColumn<QString>("in");
        QTest::addColumn<QString>("folded");
        QTest::addColumn<QString>("letters"); /**< Null: nothing to replace */
        QTest::addColumn<QString>("more_letters");
        const QString none;
        QTest::newRow("German") << "München" << "münchen" << "munchen" << "muenchen";
        QTest::newRow("Polish") << "ŁÓDŹ" << "łódź" << "lodz" << none;
        QTest::newRow("sharp s") << "Straße 17" << "straße 17" << "strase 17" << "strasse 17";
        QTest::newRow("Danish") << "ÅRHUS" << "århus" << "arhus" << "aarhus";
        QTest::newRow("Icelandic") << "Þórshöfn" << "þórshöfn" << "torshofn" << "thórshoefn";
        QTest::newRow("Cyrillic") << "Москва" << "москва" << none << none;
        QTest::newRow("Greek isn't changed") << "Αθήνα" << "Αθήνα" << none << none;
        QTest::newRow("ASCII") << "Plain/WORD" << "plain/word" << none << none;
        QTest::newRow("Japanese") << "日本" << "日本" << none << none;
        QTest::newRow("empty") << "" << "" << none << none;
        /* new: macOS uses separate characters for the marks */
        QTest::newRow("decomposed") << QString("München").normalized(QString::NormalizationForm_D) << "münchen"
                                    << "munchen" << "muenchen";
    }

    void casefold() {
        QFETCH(QString, in);
        QFETCH(QString, folded);
        QFETCH(QString, letters);
        QFETCH(QString, more_letters);
        const std::string result = linguistics_casefold(in.toStdString());
        const auto expanded = [&](int mode) {
            const std::optional<std::string> text = linguistics_expand_special(result, mode);
            return text ? QString::fromStdString(*text) : QString();
        };
        QCOMPARE(QString::fromStdString(result), folded);
        QCOMPARE(expanded(1), letters);
        QCOMPARE(expanded(2), more_letters);
    }

    void comparesNames() {
        const int all = linguistics_cmp_expand | linguistics_cmp_partial | linguistics_cmp_words;
        QVERIFY(!linguistics_compare("München", "münchen", 0));
        QVERIFY(linguistics_compare("München", "munchen", 0));
        QVERIFY(!linguistics_compare("München", "munchen", linguistics_cmp_expand));
        QVERIFY(!linguistics_compare("München", "muenchen", linguistics_cmp_expand));
        QVERIFY(linguistics_compare("München", "mün", linguistics_cmp_expand));
        QVERIFY(!linguistics_compare("München", "mün", linguistics_cmp_partial));
        QVERIFY(linguistics_compare("Bad München", "münchen", linguistics_cmp_expand));
        QVERIFY(!linguistics_compare("Bad München", "münchen", linguistics_cmp_words));
        QVERIFY(!linguistics_compare("Saint-Étienne", "eti", all));
        QVERIFY(linguistics_compare("Saint-Étienne", "tienne", all));
        QVERIFY(linguistics_compare("a", "b", 0) < 0);
        QVERIFY(linguistics_compare("B", "a", 0) > 0);
    }

    void matchesStreetNames() {
        const auto match = [](const char *a, const char *b) {
            const bool ret = linguistics_name_match(a, b);
            return ret == bool(linguistics_name_match(b, a)) ? int(ret) : -1;
        };
        QCOMPARE(match("Alamo Place", "Alamo Place"), 1);
        QCOMPARE(match("Alamo Place", "East Alamo Place"), 1);
        QCOMPARE(match("Alamo Place", "E ALAMO place"), 1);
        QCOMPARE(match("Mill Road", "Mill Road West"), 1);
        QCOMPARE(match("Mill Road", "North Mill Road West"), 1);
        QCOMPARE(match("West Street", "North West Street"), 1);
        QCOMPARE(match("Hauptstraße", "HAUPTSTRASSE"), 1);
        QCOMPARE(match("Karl-Marx-Straße", "Karl Marx Straße"), 1);
        /* other streets */
        QCOMPARE(match("West Alamo Place", "East Alamo Place"), 0);
        QCOMPARE(match("Alamo Lane", "East Alamo Place"), 0);
        QCOMPARE(match("Place", "Alamo Place"), 0);
        QCOMPARE(match("Hauptstraße", "Alte Hauptstraße"), 0);
        QCOMPARE(match("Mill Road", "Mill Road Bridge"), 0);
        QCOMPARE(match("West", "North West"), 0);
        QCOMPARE(match("", "West"), 0);
    }

    // ---- paths

    void expandsPaths() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("sub/one"));
        QVERIFY(QDir(dir.path()).mkpath("sub/two"));
        for (const char *name : {"b.bin", "a.bin", "a.txt", "with space.bin", "sub/two/c.bin"}) {
            QFile file(dir.filePath(name));
            QVERIFY(file.open(QFile::WriteOnly));
        }
        qputenv("NAVIT_TEST_DIR", dir.path().toUtf8());
        const auto expand = [&](const QString &path) {
            QStringList ret;
            for (const QString &found : NavitPaths::expand(path)) ret << QString(found).replace(dir.path(), "DIR");
            return ret;
        };
        QCOMPARE(expand("$NAVIT_TEST_DIR/a.txt"), QStringList{"DIR/a.txt"});
        QCOMPARE(expand("${NAVIT_TEST_DIR}/a.txt"), QStringList{"DIR/a.txt"});
        QCOMPARE(expand("$NAVIT_TEST_DIR/*.bin"), (QStringList{"DIR/a.bin", "DIR/b.bin", "DIR/with space.bin"}));
        QCOMPARE(expand("$NAVIT_TEST_DIR/?.txt"), QStringList{"DIR/a.txt"});
        QCOMPARE(expand("$NAVIT_TEST_DIR/sub/*/c.*"), QStringList{"DIR/sub/two/c.bin"});
        QCOMPARE(expand("$NAVIT_TEST_DIR/*.missing"), QStringList{"DIR/*.missing"});
        QCOMPARE(expand("$NAVIT_TEST_DIR/with space.bin"), QStringList{"DIR/with space.bin"});
        QCOMPARE(expand("costs $ 5"), QStringList{"costs $ 5"});
        /* the name of a folder can look like a variable */
        QVERIFY(QDir(dir.path()).mkdir("us$er"));
        QCOMPARE(expand("$NAVIT_TEST_DIR/us$er"), QStringList{"DIR/us"});
        QCOMPARE(expand(dir.path() + "/us$er"), QStringList{"DIR/us$er"});
        QCOMPARE(expand("$NAVIT_TEST_MISSING/x"), QStringList{"/x"});
        QCOMPARE(expand("~/x"), QStringList{QDir::homePath() + "/x"});
        /* the variables in the value of a variable aren't replaced, that could be an endless loop */
        qputenv("NAVIT_TEST_DIR", "$NAVIT_TEST_DIR");
        QCOMPARE(expand("$NAVIT_TEST_DIR"), QStringList{"$NAVIT_TEST_DIR"});
        qunsetenv("NAVIT_TEST_DIR");
    }

    void findsConfigFiles() {
        QTemporaryDir user, share;
        const auto write = [](const QString &path) { return QFile(path).open(QIODevice::WriteOnly); };
        QVERIFY(write(user.filePath("test_b.json")));
        QVERIFY(write(share.filePath("test_a.json")));
        QVERIFY(write(share.filePath("test_b.json")));
        QVERIFY(write(share.filePath("test_c.xml")));
        qputenv("NAVIT_USER_DATADIR", user.path().toLocal8Bit());
        qputenv("NAVIT_SHAREDIR", share.path().toLocal8Bit());
        const auto cleanup = qScopeGuard([] {
            qunsetenv("NAVIT_USER_DATADIR");
            qunsetenv("NAVIT_SHAREDIR");
        });
        const QStringList files{
            user.filePath("test_b.json"), share.filePath("test_a.json"), share.filePath("test_b.json")};
        QCOMPARE(NavitPaths::findConfigFiles("test_*.json"), files);
        QCOMPARE(NavitPaths::resolveConfigFile("test_b.json"), files[0]);
        QCOMPARE(NavitPaths::resolveConfigFile("test_a.json"), files[1]);
        QCOMPARE(NavitPaths::resolveConfigFile("test_d.json"), "test_d.json");
    }

    /** The values are the ones that main_init() of the C code has set */
    void setsDefaultsOfEnvironment() {
        static const char *const names[] = {"NAVIT_PREFIX",    "NAVIT_LIBDIR",       "NAVIT_SHAREDIR",
                                            "NAVIT_LOCALEDIR", "NAVIT_USER_DATADIR", "NAVIT_LIBPREFIX",
                                            "NAVIT_MAPS_DIR",  "NAVIT_VOICES_DIR",   "HOME",
                                            "LC_NUMERIC"};
        QHash<QByteArray, QByteArray> previous;
        for (const char *name : names)
            if (qEnvironmentVariableIsSet(name)) previous[name] = qgetenv(name);
        const QByteArray locale = std::setlocale(LC_ALL, nullptr);
        const QString folder = QDir::currentPath();
        QTemporaryDir dir; /* is removed after the guard has left it */
        const auto cleanup = qScopeGuard([&] {
            for (const char *name : names) previous.contains(name) ? qputenv(name, previous[name]) : qunsetenv(name);
            std::setlocale(LC_ALL, locale.constData());
            QDir::setCurrent(folder);
        });
        const auto reset = [] {
            for (const char *name : names) qunsetenv(name);
            qputenv("HOME", "/home/test");
        };
        const auto value = [](const char *name) { return qEnvironmentVariable(name); };
        QVERIFY(dir.isValid());
        QVERIFY(QDir::setCurrent(dir.path()));

        /* installed, the prefix is the folder above the one of the program */
        reset();
        NavitPaths::initEnvironment("/test/navit/bin/navit");
        QCOMPARE(value("NAVIT_PREFIX"), "/test/navit");
        QCOMPARE(value("NAVIT_LIBDIR"), "/test/navit/navit/");
        QCOMPARE(value("NAVIT_SHAREDIR"), "/test/navit/");
        QCOMPARE(value("NAVIT_LOCALEDIR"), "/test/navit/");
        QCOMPARE(value("NAVIT_USER_DATADIR"), "/home/test/.navit");
        QVERIFY(!qEnvironmentVariableIsSet("NAVIT_LIBPREFIX"));
        QCOMPARE(value("NAVIT_MAPS_DIR"), "/home/test/.navit/maps");
        QCOMPARE(value("NAVIT_VOICES_DIR"), "/home/test/.navit/voices");
        QCOMPARE(value("LC_NUMERIC"), "C");
        QCOMPARE(std::setlocale(LC_NUMERIC, nullptr), "C");

        /* another name or folder of the program: the prefix of the build, which the test doesn't know */
        for (const char *program : {"/test/navit/bin/navit.exe", "/test/navit/navit", "/bin/navit", ""}) {
            reset();
            NavitPaths::initEnvironment(program);
            const QString prefix = value("NAVIT_PREFIX");
            QVERIFY2(!prefix.isEmpty() && prefix != "/test/navit", program);
            QCOMPARE(value("NAVIT_LIBDIR"), prefix + "/navit/");
            QCOMPARE(value("NAVIT_SHAREDIR"), prefix + "/");
        }

        /* what is set is kept */
        reset();
        qputenv("NAVIT_PREFIX", "/custom");
        qputenv("NAVIT_SHAREDIR", "/my/share");
        NavitPaths::initEnvironment("/test/navit/bin/navit");
        QCOMPARE(value("NAVIT_PREFIX"), "/custom");
        QCOMPARE(value("NAVIT_LIBDIR"), "/custom/navit/");
        QCOMPARE(value("NAVIT_SHAREDIR"), "/my/share");
        QCOMPARE(value("NAVIT_LOCALEDIR"), "/custom/");
        QCOMPARE(value("NAVIT_MAPS_DIR"), "/home/test/.navit/maps");

        /* without HOME, which is usual on Windows, it is the folder that Qt knows for the user. This is new */
        reset();
        qunsetenv("HOME");
        NavitPaths::initEnvironment("/test/navit/bin/navit");
        QCOMPARE(value("NAVIT_USER_DATADIR"), QDir::homePath() + "/.navit");
        QCOMPARE(value("NAVIT_MAPS_DIR"), QDir::homePath() + "/.navit/maps");

        /* in the folder of a build everything is there, whatever the program is */
        const QString current = QDir::toNativeSeparators(QDir::currentPath());
        for (const char *marker : {"Makefile", "THIS_IS_THE_NAVIT_WORKING_DIR"}) {
            QFile file(dir.filePath(marker));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.close();
            reset();
            NavitPaths::initEnvironment("/test/navit/bin/navit");
            QCOMPARE(value("NAVIT_PREFIX"), current);
            QCOMPARE(value("NAVIT_LIBDIR"), current);
            QCOMPARE(value("NAVIT_SHAREDIR"), current);
            QCOMPARE(value("NAVIT_LOCALEDIR"), current + "/../locale");
            QCOMPARE(value("NAVIT_USER_DATADIR"), current);
            QCOMPARE(value("NAVIT_LIBPREFIX"), "*/.libs/");
            QCOMPARE(value("NAVIT_MAPS_DIR"), "/home/test/.navit/maps");
            QVERIFY(file.remove());
        }
        reset();
        QVERIFY(QFile(dir.filePath("Makefile")).open(QIODevice::WriteOnly));
        qputenv("NAVIT_PREFIX", "/custom");
        qputenv("NAVIT_USER_DATADIR", "/my/data");
        NavitPaths::initEnvironment("/test/navit/bin/navit");
        QCOMPARE(value("NAVIT_PREFIX"), "/custom");
        QCOMPARE(value("NAVIT_LIBDIR"), "/custom");
        QCOMPARE(value("NAVIT_LOCALEDIR"), "/custom/../locale");
        QCOMPARE(value("NAVIT_USER_DATADIR"), "/my/data");
    }
};

QTEST_GUILESS_MAIN(TestUtilities)
#include "testUtilities.moc"
