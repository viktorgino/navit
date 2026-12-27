/**
 * @file
 * @brief When Navit asks for newer maps by itself, and which networks it uses
 *
 * The clock and the network are invented here, so nothing depends on the ones of the device.
 */

#include <memory>

#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTimeZone>

#include "core/map_settings.h"
#include "map_fixture.h"
#include "map_program.h"
#include "published_package.h"

#ifdef NAVIT_TEST_STATIC_PLUGINS
#include <QtPlugin>
/* only these, see CMakeLists.txt */
Q_IMPORT_PLUGIN(BinfileMapPlugin)
Q_IMPORT_PLUGIN(TextfileMapPlugin)
Q_IMPORT_PLUGIN(PmtilesMapPlugin)
#endif

using namespace Publishing;

/** @brief A network that is as the test wants it */
class InventedNetwork : public NetworkWatcher {
   public:
    explicit InventedNetwork(std::optional<bool> is_costly) { set(is_costly); }
    void set(std::optional<bool> is_costly) { setCostly(is_costly); }
};

class TestMapUpdates : public QObject {
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<Server> m_server;
    std::shared_ptr<InventedNetwork> m_network;
    QDateTime m_now;
    int m_looks = 0; /**< So often somebody has asked for the time */

    /** In the list of the server, so the clock is later */
    static QDateTime today() { return QDateTime(QDate(2026, 12, 24), QTime(12, 0), QTimeZone::UTC); }
    static Package package(qint64 build = first_build, const char *region = "xx-one") {
        return Package(PackageFolder(region, "One", build));
    }

    MapManagerOptions options() {
        MapManagerOptions ret = options_for(m_server->address(), m_dir->filePath("catalog.json"));
        ret.settings_file = settingsFile();
        ret.network = m_network;
        ret.updates.first = ret.updates.look = std::chrono::milliseconds(5);
        ret.updates.try_again = std::chrono::milliseconds(0);
        ret.updates.now = [this] {
            m_looks++;
            return m_now;
        };
        return ret;
    }
    QString settingsFile() const { return m_dir->filePath("user/map_settings.json"); }
    std::unique_ptr<Program> start() { return start(options()); }
    std::unique_ptr<Program> start(const MapManagerOptions &options) {
        auto ret = std::make_unique<Program>(m_dir->filePath("maps"), options);
        return QTest::qWaitFor([&] { return ret->manager->isLoaded(); }, long_time) ? std::move(ret) : nullptr;
    }
    /** With a map that was downloaded, like the user does it */
    std::unique_ptr<Program> startWithMap() {
        m_server->publish(package());
        std::unique_ptr<Program> ret = start();
        if (!ret) return nullptr;
        ret->manager->loadCatalog();
        if (!QTest::qWaitFor([&] { return ret->manager->catalog() != nullptr; }, long_time)) return nullptr;
        if (!ret->manager->install("xx-one")) return nullptr;
        const auto is_there = [&] { return ret->state() == MapState::Installed && !ret->region().is_wanted; };
        if (!QTest::qWaitFor(is_there, long_time)) return nullptr;
        m_server->http.requests.clear();
        return ret;
    }
    int checks() const {
        int ret = 0;
        for (const FileServer::Request &request : m_server->http.requests) ret += request.path == "/maps/catalog.json";
        return ret;
    }
    /** Everything that is due has happened after that */
    bool lookOften(const Program &program) {
        const int before = m_looks;
        return QTest::qWaitFor([&] { return m_looks > before + 5 && !program.manager->isLoadingCatalog(); }, long_time);
    }

   private slots:
    void initTestCase() {
        qputenv("LC_ALL", "C");
        QVERIFY(MapFixture::init());
    }
    void init() {
        m_dir = std::make_unique<QTemporaryDir>();
        QVERIFY(m_dir->isValid());
        m_server = std::make_unique<Server>();
        m_network = std::make_shared<InventedNetwork>(false);
        m_now = today();
        m_looks = 0;
    }

#pragma region Settings

    void remembersTheChoice() {
        const QString file = m_dir->filePath("new/folder/settings.json");
        QCOMPARE(MapSettings::read(file), MapSettings());
        const MapSettings settings{.checks_updates = false, .needs_wifi = true, .checked = today(), .seen_list = 7};
        QVERIFY(settings.write(file));
        QCOMPARE(MapSettings::read(file), settings);
        QVERIFY(MapSettings().write(file));
        QCOMPARE(MapSettings::read(file), MapSettings());
    }

    void ignoresDamagedSettings_data() {
        QTest::addColumn<QByteArray>("content");
        QTest::newRow("empty") << QByteArray();
        QTest::newRow("no JSON") << QByteArray("{\"check_updates\": tr");
        QTest::newRow("list") << QByteArray("[true]");
        QTest::newRow("other types") << QByteArray(
            R"({"check_updates": "yes", "wifi_only": 1, "checked": "soon", "seen_list": {}})");
        QTest::newRow("large") << QByteArray(1'000'000, ' ');
    }
    void ignoresDamagedSettings() {
        QFETCH(const QByteArray, content);
        QFile file(m_dir->filePath("settings.json"));
        QVERIFY(file.open(QIODevice::WriteOnly) && file.write(content) == content.size());
        file.close();
        QCOMPARE(MapSettings::read(file.fileName()), MapSettings());
    }

#pragma endregion
#pragma region Check

    /** The user is asked once, when there is a map that can have updates */
    void asksOnlyWhenTheUserWantsIt() {
        std::unique_ptr<Program> program = start();
        QVERIFY(program);
        QVERIFY(!program->manager->checksUpdates() && !program->manager->offersUpdateCheck());
        program = startWithMap();
        QVERIFY(program);
        QVERIFY(program->manager->offersUpdateCheck());
        m_now = m_now.addDays(30);
        QTest::qWait(100);
        QCOMPARE(m_server->http.requests.size(), 0);
        program->manager->setChecksUpdates(false);
        QVERIFY(!program->manager->offersUpdateCheck());
        program.reset();
        program = start();
        QVERIFY(program);
        QTRY_VERIFY_WITH_TIMEOUT(program->manager->catalog(), long_time);
        QVERIFY(!program->manager->offersUpdateCheck());
        QTest::qWait(100);
        QCOMPARE(m_server->http.requests.size(), 0);

        program->manager->setChecksUpdates(true);
        QTRY_COMPARE_WITH_TIMEOUT(checks(), 1, long_time);
    }

    /** Whoever installs Navit for others can switch it on. The choice of the user still wins. */
    void usesTheConfiguration() {
        QVERIFY(startWithMap());
        MapManagerOptions with_check = options();
        with_check.check_updates = true;
        with_check.wifi_only = false;
        m_now = m_now.addDays(2);
        std::unique_ptr<Program> program = start(with_check);
        QVERIFY(program);
        QVERIFY(program->manager->checksUpdates() && !program->manager->needsWifi());
        QTRY_COMPARE_WITH_TIMEOUT(checks(), 1, long_time);
        QVERIFY(!program->manager->offersUpdateCheck());
        program->manager->setChecksUpdates(false);
        program->manager->setNeedsWifi(true);
        program.reset();
        program = start(with_check);
        QVERIFY(program);
        QVERIFY(!program->manager->checksUpdates() && program->manager->needsWifi());
    }

    /** Only the list, and never a map. There has to be a map that could be old. */
    void asksOnceADay() {
        std::unique_ptr<Program> program = startWithMap();
        QVERIFY(program);
        program->manager->setChecksUpdates(true);
        /* the user has just loaded the list */
        QVERIFY(lookOften(*program));
        QCOMPARE(m_server->http.requests.size(), 0);
        m_now = m_now.addSecs(23 * 3600);
        QVERIFY(lookOften(*program));
        QCOMPARE(m_server->http.requests.size(), 0);

        m_server->publish(package(second_build));
        for (int day = 1; day <= 3; day++) {
            m_now = m_now.addSecs(24 * 3600);
            QTRY_COMPARE_WITH_TIMEOUT(checks(), day, long_time);
            QVERIFY(lookOften(*program));
            QCOMPARE(checks(), day);
            QCOMPARE(int(program->state()), int(MapState::UpdateAvailable));
            /* the next start doesn't do it again */
            program.reset();
            program = start();
            QVERIFY(program && lookOften(*program));
            QCOMPARE(checks(), day);
        }
        for (const FileServer::Request &request : std::as_const(m_server->http.requests))
            QVERIFY2(request.path.startsWith("/maps/catalog.json"), request.path);
        QCOMPARE(program->manager->lastCheck(), m_now);

        QVERIFY(program->manager->remove("xx-one"));
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state()), int(MapState::Available), long_time);
        m_now = m_now.addDays(3);
        QTest::qWait(100);
        QCOMPARE(checks(), 3);
    }

    /** Each step is another time of the clock, and whether that is a reason to ask */
    void survivesAWrongClock_data() {
        QTest::addColumn<QList<QDateTime>>("times");
        QTest::addColumn<QByteArray>("steps");
        const QDateTime past = QDateTime::fromSecsSinceEpoch(100, QTimeZone::UTC), future = today().addYears(14);
        /* `+` checks, `-` doesn't, and before that `s` for another start of the program */
        QTest::newRow("no battery") << QList{past, past, past.addSecs(3600), today().addDays(1), past, past}
                                    << QByteArray("-,s-,-,+,s-,s-");
        QTest::newRow("future") << QList{future, future, today(), today().addDays(1), today().addDays(1).addSecs(60)}
                                << QByteArray("+,s-,s-,s+,s-");
        QTest::newRow("back and forth in one run")
            << QList{future, today(), future, today(), future, today().addDays(2), future}
            << QByteArray("+,-,-,-,-,-,-");
        QTest::newRow("corrected by some minutes")
            << QList{today().addDays(1), today().addDays(1).addSecs(-600), today().addDays(2)} << QByteArray("+,-,+");
        QTest::newRow("invalid") << QList{QDateTime(), QDateTime(), today().addDays(1)} << QByteArray("-,s-,+");
    }
    void survivesAWrongClock() {
        QFETCH(const QList<QDateTime>, times);
        QFETCH(const QByteArray, steps);
        std::unique_ptr<Program> program = startWithMap();
        QVERIFY(program);
        program->manager->setChecksUpdates(true);
        QVERIFY(lookOften(*program));
        const QByteArrayList all = steps.split(',');
        QCOMPARE(all.size(), times.size());
        int expected = 0;
        for (qsizetype i = 0; i < all.size(); i++) {
            if (all[i].startsWith('s')) program.reset();
            m_now = times[i];
            if (!program) program = start();
            QVERIFY(program);
            if (all[i].endsWith('+')) expected++;
            QTRY_COMPARE_WITH_TIMEOUT(checks(), expected, long_time);
            QVERIFY(lookOften(*program));
            QVERIFY2(checks() == expected, QByteArray::number(i));
        }
    }

    /** What counts then is how long the program runs */
    void asksWithoutAUsefulClock() {
        std::unique_ptr<Program> program = startWithMap();
        QVERIFY(program);
        program->manager->setChecksUpdates(true);
        program.reset();
        MapManagerOptions with_short_days = options();
        with_short_days.updates.interval = std::chrono::milliseconds(300);
        m_now = QDateTime::fromSecsSinceEpoch(100, QTimeZone::UTC);
        program = start(with_short_days);
        QVERIFY(program);
        QTRY_VERIFY_WITH_TIMEOUT(checks() >= 2, long_time);
    }

    /** Nobody has asked for it, so nobody has to know that it didn't work */
    void failsQuietly() {
        const std::unique_ptr<Program> program = startWithMap();
        QVERIFY(program);
        MapManager &manager = *program->manager;
        const quint16 port = m_server->http.port();
        manager.setChecksUpdates(true);
        m_server->http.stop();
        const QDateTime last = manager.lastCheck();
        m_now = m_now.addDays(1);
        QSignalSpy changed(&manager, &MapManager::catalogChanged);
        QTRY_VERIFY_WITH_TIMEOUT(changed.size() >= 2, long_time); /* it begins and ends */
        QVERIFY(!manager.catalogProblem());
        QCOMPARE(manager.lastCheck(), last);
        QVERIFY(m_server->http.start(port));
        QTRY_COMPARE_WITH_TIMEOUT(manager.lastCheck(), m_now, long_time);
        QVERIFY(lookOften(*program));
        QCOMPARE(checks(), 1);

        /* the server doesn't want to, so it isn't asked all the time */
        m_server->http.usual = {.status = 403};
        m_now = m_now.addDays(1);
        QTRY_COMPARE_WITH_TIMEOUT(checks(), 2, long_time);
        QVERIFY(lookOften(*program));
        QCOMPARE(checks(), 2);
        QVERIFY(!manager.catalogProblem());
        /* the user wants to know it */
        manager.loadCatalog();
        QTRY_VERIFY_WITH_TIMEOUT(!manager.isLoadingCatalog(), long_time);
        QVERIFY(manager.catalogProblem());
    }

    /** A mark for updates goes away when the user has seen them, and comes back with other ones */
    void marksUpdatesOnce() {
        std::unique_ptr<Program> program = startWithMap();
        QVERIFY(program);
        QVERIFY(!program->manager->hasNewUpdates());
        program->manager->setChecksUpdates(true);
        m_server->publish(package(first_build, "xx-two"));
        m_now = m_now.addDays(1);
        QTRY_COMPARE_WITH_TIMEOUT(program->manager->catalog()->number, 2, long_time);
        QVERIFY(!program->manager->hasNewUpdates());
        m_server->publish(package(second_build));
        m_now = m_now.addDays(1);
        QTRY_VERIFY_WITH_TIMEOUT(program->manager->hasNewUpdates(), long_time);
        program.reset();
        program = start();
        QVERIFY(program);
        QTRY_VERIFY_WITH_TIMEOUT(program->manager->hasNewUpdates(), long_time);
        program->manager->markUpdatesSeen();
        QVERIFY(!program->manager->hasNewUpdates());
        program.reset();
        program = start();
        QVERIFY(program);
        QTRY_VERIFY_WITH_TIMEOUT(program->manager->catalog(), long_time);
        QVERIFY(!program->manager->hasNewUpdates());
        m_server->publish(package(second_build + 1));
        m_now = m_now.addDays(1);
        QTRY_VERIFY_WITH_TIMEOUT(program->manager->hasNewUpdates(), long_time);
    }

#pragma endregion
#pragma region Network

    void waitsForWifi() {
        const std::unique_ptr<Program> program = startWithMap();
        QVERIFY(program);
        MapManager &manager = *program->manager;
        QVERIFY(manager.knowsNetwork() && manager.needsWifi());
        manager.setChecksUpdates(true);
        m_network->set(true);
        m_server->publish(package(second_build));
        m_now = m_now.addDays(1);
        QVERIFY(lookOften(*program));
        QCOMPARE(m_server->http.requests.size(), 0);
        /* the user wants the list now, and it is small */
        manager.loadCatalog();
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state()), int(MapState::UpdateAvailable), long_time);
        m_server->http.requests.clear();

        QVERIFY(manager.install("xx-one"));
        QTRY_VERIFY_WITH_TIMEOUT(program->region().waits_for_wifi, long_time);
        QCOMPARE(int(program->state()), int(MapState::Queued));
        QVERIFY(lookOften(*program));
        QCOMPARE(m_server->http.requests.size(), 0);
        m_network->set(false);
        QTRY_COMPARE_WITH_TIMEOUT(program->region().installed_build, second_build, long_time);
        QVERIFY(!program->region().waits_for_wifi);
    }

    void goesOnAnyway() {
        std::unique_ptr<Program> program = startWithMap();
        QVERIFY(program);
        m_network->set(true);
        m_server->publish(package(first_build, "xx-two"));
        m_server->publish(package(first_build, "xx-three"));
        program->manager->loadCatalog();
        QTRY_VERIFY_WITH_TIMEOUT(program->manager->install("xx-two"), long_time);
        QVERIFY(program->manager->install("xx-three"));
        QTRY_VERIFY_WITH_TIMEOUT(program->region("xx-three").waits_for_wifi, long_time);
        program->manager->downloadAnyway("xx-three");
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state("xx-three")), int(MapState::Installed), long_time);
        QVERIFY(program->region("xx-two").waits_for_wifi);
        /* the next start waits as well */
        program.reset();
        program = start();
        QVERIFY(program);
        QVERIFY(program->region("xx-two").waits_for_wifi);
        /* and without the setting nothing waits */
        program->manager->setNeedsWifi(false);
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state("xx-two")), int(MapState::Installed), long_time);
    }

    /** What was loaded with Wi-Fi stays */
    void stopsWhenTheWifiIsGone() {
        Package map = package(second_build);
        map.folder.routing.append(QByteArray(100'000, 'r'));
        map.pack();
        const std::unique_ptr<Program> program = startWithMap();
        QVERIFY(program);
        MapManager &manager = *program->manager;
        m_server->publish(map);
        manager.loadCatalog();
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state()), int(MapState::UpdateAvailable), long_time);
        m_server->http.requests.clear();
        /* the first file after the manifest stops in the middle */
        m_server->http.answers = {{}, {.silent_after = 100}};
        QVERIFY(manager.install("xx-one"));
        /* before that it counts what is taken over from the installed map */
        QTRY_VERIFY_WITH_TIMEOUT(program->state() == MapState::Downloading && program->region().done >= 100, long_time);
        m_network->set(true);
        QTRY_VERIFY_WITH_TIMEOUT(program->region().waits_for_wifi, long_time);
        QCOMPARE(program->region().installed_build, first_build);
        const qsizetype before = m_server->http.requests.size();
        QTest::qWait(50);
        QCOMPARE(m_server->http.requests.size(), before);
        m_network->set(false);
        QTRY_COMPARE_WITH_TIMEOUT(program->region().installed_build, second_build, long_time);
        QCOMPARE(m_server->http.requests[before].first, 100);
    }

    /** They don't need any network */
    void doesNotWaitWithFiles() {
        m_network->set(true);
        const QString path = m_dir->filePath("one.waypack");
        QVERIFY(VectorMap::Archive::writeFile(path, tar(waypack(package(), &m_server->key))));
        MapManagerOptions with_drive = options();
        with_drive.drives = [this] { return std::vector<StorageDrive>{{.folder = m_dir->path()}}; };
        const std::unique_ptr<Program> program = start(with_drive);
        QVERIFY(program);
        program->manager->lookForFiles(true);
        QTRY_VERIFY_WITH_TIMEOUT(program->manager->installFile(path), long_time);
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state()), int(MapState::Installed), long_time);
    }

    /** Where the system tells nothing about the network, there is nothing to choose and nothing to wait for */
    void ignoresAnUnknownNetwork() {
        m_network->set(std::nullopt);
        const std::unique_ptr<Program> program = startWithMap();
        QVERIFY(program);
        QVERIFY(!program->manager->knowsNetwork());
        MapManagerOptions without = options();
        without.network.reset();
        const std::unique_ptr<Program> other = start(without);
        QVERIFY(other);
        QVERIFY(!other->manager->knowsNetwork());
    }

#pragma endregion
};

QTEST_GUILESS_MAIN(TestMapUpdates)

#include "testMapUpdates.moc"
