/**
 * @file
 * @brief Installs, updates and removes maps from a server of its own, and stops in the middle of each step
 *
 * Its own program is started as another process that ends without any warning, see kill_yourself().
 */

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QScopeGuard>
#include <QSemaphore>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <QTimer>

#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <csignal>
#endif

#include "core/installed_maps.h"
#include "core/map_manager.h"
#include "core/map_set.h"
#include "core/map_swapper.h"
#include "map_fixture.h"
#include "published_package.h"
#include "sanitizers.h"
#ifdef NAVIT_ENABLE_PACKAGE_SEARCH
#include "search_file.h"
#endif
#include "test_parts.h"

#ifdef NAVIT_TEST_STATIC_PLUGINS
#include <QtPlugin>
/* only these, see CMakeLists.txt */
Q_IMPORT_PLUGIN(BinfileMapPlugin)
Q_IMPORT_PLUGIN(TextfileMapPlugin)
Q_IMPORT_PLUGIN(PmtilesMapPlugin)
#endif

using namespace Publishing;

/** In ms, for what has to happen. It is only that long if something is wrong. */
static constexpr int long_time = 30000 * slower;

static constexpr qint64 first_build = 2026110101, second_build = 2026120101;

/** Navit knows the key number 1 here, which it never does otherwise */
static MapManagerOptions options_for(const QUrl &catalog, const QString &catalog_file = {}) {
    MapManagerOptions ret;
    ret.catalog = catalog;
    ret.catalog_file = catalog_file;
    ret.store.may_create_folder = true;
    ret.store.keys = {Key::example(1).open};
    ret.store.reserve = 0;
    ret.downloads.allow_local_http = true;
    /* the other tests that run at the same time would take all of the processor */
    ret.downloads.priority = QThread::NormalPriority;
    ret.downloads.first_delay = std::chrono::milliseconds(10);
    ret.downloads.longest_delay = std::chrono::milliseconds(50);
    ret.downloads.longest_silence = std::chrono::milliseconds(long_time);
    return ret;
}

/** @brief What Navit does at its start: it opens the maps, and tells the manager which ones */
struct Program {
    MapCollection maps;
    std::unique_ptr<MapManager> manager;

    Program(const QString &folder, const MapManagerOptions &options)
        : maps(MapCollection::open({{.type = "package", .path = folder}})),
          manager(std::make_unique<MapManager>(folder, options)) {
        manager->setMapsInUse(used());
    }

    QStringList used() const {
        QStringList ret;
        for (const Map &map : maps.all()) ret << map.options().path;
        return ret;
    }
    MapRegion region(const QString &id = "xx-one") const {
        return manager->region(id).value_or(MapRegion{.state = MapState::Available});
    }
    MapState state(const QString &id = "xx-one") const { return region(id).state; }
    MapFailure failure(const QString &id = "xx-one") const { return region(id).problem.failure; }
};

/** @brief A program that also uses what changes while it runs, with the same connections as in Navit */
struct LiveProgram : Program {
    MapSwapState obstacle = MapSwapState::Done;
    QStringList notices;
    std::mutex mutex; /**< For the maps, the thread of the swapper also asks for them */
    std::unique_ptr<MapSwapper> swapper;

    LiveProgram(const QString &folder, const MapManagerOptions &options) : Program(folder, options) {
        const auto use = [this](const MapCollection &next, const std::function<void()> &done) {
            {
                const std::lock_guard lock(mutex);
                maps = next;
            }
            done();
        };
        swapper = std::make_unique<MapSwapper>(
            MapSources{.folder = folder},
            MapSwapper::Program{
                .maps = [this] { return current(); }, .use = use, .obstacle = [this] { return obstacle; }},
            MapSwapper::Times{
                .settle = std::chrono::milliseconds(50),
                .interval = std::chrono::milliseconds(20),
                .longest = std::chrono::hours(1),
                .look = std::chrono::milliseconds(50)});
        QObject::connect(manager.get(), &MapManager::othersInstalled, swapper.get(), &MapSwapper::request);
        QObject::connect(swapper.get(), &MapSwapper::packagesChanged, manager.get(), &MapManager::setMapsInUse);
        QObject::connect(swapper.get(), &MapSwapper::storageChanged, manager.get(), &MapManager::storageChanged);
        QObject::connect(
            swapper.get(), &MapSwapper::stateChanged, manager.get(), [this] { manager->setSwap(swapper->state()); });
        QObject::connect(
            swapper.get(), &MapSwapper::noticed, manager.get(), [this](const QString &text) { notices << text; });
    }

    /** The builds of the maps that are open */
    QStringList builds() const {
        QStringList ret;
        for (const Map &map : maps.all()) ret << map.package()->region + ' ' + QString::number(map.package()->build);
        return ret;
    }
    bool isReady() const { return manager->showsInstalledMaps() && manager->swap() == MapSwapState::Done; }
    MapCollection current() {
        const std::lock_guard lock(mutex);
        return maps;
    }
};

#pragma region Another process

static std::atomic<int> steps_left = 0;
static std::atomic<const char *> last_step = "none";

[[noreturn]] static void kill_yourself() {
#ifdef Q_OS_WIN
    TerminateProcess(GetCurrentProcess(), 99);
#else
    kill(getpid(), SIGKILL);
#endif
    std::abort();
}

/**
 * @brief Install the newest maps and delete the old ones, but end after some steps
 *
 * It returns 0 if everything was done before that.
 */
static int run_until_killed(const QStringList &arguments) {
    const QString folder = arguments[2];
    const QUrl catalog(arguments[3]);
    steps_left = arguments[4].toInt();
    MapManagerOptions options = options_for(catalog);
    options.store.at_step = [](const char *step) {
        last_step = step;
        if (steps_left-- != 1) return;
        QFile out;
        if (out.open(stdout, QIODevice::WriteOnly)) out.write(step);
        out.close();
        kill_yourself();
    };
    options.downloads.before_write = [step = options.store.at_step] { step("write a download"); };
    if (!MapFixture::init()) return 2;
    Program program(folder, options);
    /* It is ready when nothing is wanted any more, and the last build is deleted if it isn't open now */
    QTimer timer;
    bool is_started = false;
    QObject::connect(&timer, &QTimer::timeout, [&] {
        if (!program.manager->isLoaded() || !program.manager->catalog()) return;
        const MapState state = program.state();
        if (!is_started) {
            is_started = true;
            program.manager->install("xx-one");
            return;
        }
        if (state != MapState::Installed) return;
        const InstalledMaps list = InstalledMaps::read(folder);
        const auto entry = list.regions.find("xx-one");
        if (entry == list.regions.end() || entry->second.wanted) return;
        const bool was_open = program.used() == QStringList(folder + "/xx-one/" + entry->second.active);
        if (!was_open || (entry->second.previous.isEmpty() && entry->second.garbage.isEmpty()))
            QCoreApplication::quit();
    });
    /* Not all the time: on Windows a file can't be replaced while somebody reads it */
    timer.start(20);
    /* the other process shows this if it takes too long */
    QTimer::singleShot(long_time / 2, [&] {
        qWarning() << "Not ready: state" << int(program.state()) << program.region().problem.text() << "loaded"
                   << program.manager->isLoaded() << "catalog" << (program.manager->catalog() != nullptr)
                   << program.manager->catalogProblem().text() << "last step" << last_step.load();
        QCoreApplication::exit(3);
    });
    program.manager->loadCatalog();
    return QCoreApplication::exec();
}

#pragma endregion

class TestMapManager : public QObject {
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<Server> m_server;
    QString m_maps;

    MapManagerOptions options() const { return options_for(m_server->address(), m_dir->filePath("catalog.json")); }
    std::unique_ptr<Program> start() const { return start(options()); }
    std::unique_ptr<Program> start(const MapManagerOptions &options) const {
        auto ret = std::make_unique<Program>(m_maps, options);
        ret->manager->loadCatalog();
        const bool is_ready =
            QTest::qWaitFor([&] { return ret->manager->isLoaded() && !ret->manager->isLoadingCatalog(); }, long_time);
        return is_ready ? std::move(ret) : nullptr;
    }

    std::unique_ptr<LiveProgram> startLive() const {
        auto ret = std::make_unique<LiveProgram>(m_maps, options());
        ret->manager->loadCatalog();
        const bool is_ready =
            QTest::qWaitFor([&] { return ret->manager->isLoaded() && !ret->manager->isLoadingCatalog(); }, long_time);
        return is_ready ? std::move(ret) : nullptr;
    }

    static Package package(const char *region, qint64 build, const char *name = "One") {
        return Package(PackageFolder(region, name, build));
    }
    /** The names in the maps that would be opened now */
    QStringList names() const {
        QStringList ret;
        const MapCollection maps = MapCollection::open({{.type = "package", .path = m_maps}});
        MapCursor cursor(maps.maps(), {.order = 14});
        while (MapItem *item = cursor.next()) ret << item->text(attr_label);
        ret.sort();
        return ret;
    }
    /** All files and folders there, relative to it */
    QStringList all(const QString &folder = {}) const {
        QStringList ret;
        const QString root = m_maps + (folder.isEmpty() ? QString() : '/' + folder);
        QDirIterator files(
            root, QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
        while (files.hasNext()) ret << files.next().mid(root.size() + 1);
        ret.sort();
        return ret;
    }
    static QStringList installedFiles(const QString &build) {
        QStringList ret{build};
        for (const char *file : {"manifest.json", "manifest.json.sig", "routing.tar", "search.sqlite", "tiles.pmtiles"})
            ret << build + '/' + file;
        return ret;
    }
    QByteArray read(const QString &name) const {
        QFile file(m_maps + '/' + name);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }
    QList<QByteArray> requested() {
        QList<QByteArray> ret;
        for (const FileServer::Request &request : m_server->http.requests) {
            if (!request.path.contains("catalog")) ret << request.path.mid(request.path.lastIndexOf('/') + 1);
        }
        m_server->http.requests.clear();
        return ret;
    }
    InstalledRegion entry(const QString &region = "xx-one") const {
        InstalledMaps ret = InstalledMaps::read(m_maps);
        /* the one before that, because the file is just being replaced */
        for (int i = 0; ret.is_last && i < 50; i++) {
            QThread::msleep(10);
            ret = InstalledMaps::read(m_maps);
        }
        return ret.regions[region];
    }

    /** Installs what the server has, and lets the program end */
    void installNow(const char *region = "xx-one") {
        const std::unique_ptr<Program> program = start();
        QVERIFY(program && program->manager->catalog());
        QVERIFY(program->manager->install(region));
        QTRY_VERIFY2_WITH_TIMEOUT(
            program->state(region) == MapState::Installed, qPrintable(program->region(region).problem.text()),
            long_time);
    }
    /** Waits until the server was asked for the list once more */
    static bool load(MapManager &manager) {
        manager.loadCatalog();
        return QTest::qWaitFor([&] { return !manager.isLoadingCatalog(); }, long_time);
    }
    /** All bytes in the folder of the maps */
    qint64 usedSpace() const {
        qint64 ret = 0;
        QDirIterator files(m_maps, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
        while (files.hasNext()) ret += QFileInfo(files.next()).size();
        return ret;
    }
    /** The next start of the program, until everything old is deleted */
    void startAndClean() {
        const std::unique_ptr<Program> program = start();
        QVERIFY(program);
        QTRY_VERIFY_WITH_TIMEOUT(entry().previous.isEmpty() && entry().garbage.isEmpty() && !entry().wanted, long_time);
    }
    static bool copyFolder(const QString &from, const QString &to) {
        std::error_code error;
        std::filesystem::copy(
            QFileInfo(from).filesystemFilePath(), QFileInfo(to).filesystemFilePath(),
            std::filesystem::copy_options::recursive, error);
        return !error;
    }
    static void deleteFolder(const QString &path) { QVERIFY(QDir(path).removeRecursively()); }

    /** A junction on Windows, everybody can make these. Otherwise a symbolic link. */
    static bool makeLink(const QString &target, const QString &name) {
#ifdef Q_OS_WIN
        QProcess process;
        process.start("cmd", {"/c", "mklink", "/J", QDir::toNativeSeparators(name), QDir::toNativeSeparators(target)});
        return process.waitForFinished(long_time) && process.exitCode() == 0;
#else
        return QFile::link(target, name);
#endif
    }
    static void removeLink(const QString &name) {
#ifdef Q_OS_WIN
        QVERIFY(QDir().rmdir(name));
#else
        QVERIFY(QFile::remove(name));
#endif
    }

    /**
     * End at each step, start again, and look whether there is a map at every moment
     *
     * @param before The names in the map before, or none
     */
    void killAtEveryStep(const QStringList &before, const QString &build) {
        const QString first = m_dir->filePath("first");
        QVERIFY(QDir().exists(m_maps) || QDir().mkpath(m_maps));
        QVERIFY(copyFolder(m_maps, first));
        const QUrl catalog = m_server->address();
        QStringList steps;
        for (int step = 1;; step++) {
            QVERIFY(step < 1000);
            deleteFolder(m_maps);
            QVERIFY(copyFolder(first, m_maps));
            QProcess process;
            process.start(
                QCoreApplication::applicationFilePath(),
                {"--until-killed", m_maps, catalog.toString(), QString::number(step)});
            QVERIFY(process.waitForStarted());
            QTRY_COMPARE_WITH_TIMEOUT(process.state(), QProcess::NotRunning, long_time);
            const bool is_ready = process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
            steps << process.readAllStandardOutput();
            const QByteArray place = QByteArray::number(step) + ' ' + steps.last().toLatin1();
            if (!is_ready) QVERIFY2(!steps.last().isEmpty(), place + process.readAllStandardError());

            const QStringList now = names();
            QVERIFY2(now == before || now == QStringList("New"), place + ": " + now.join(' ').toLatin1());
            {
                /* it goes on by itself, unless nobody has asked for it yet */
                const std::unique_ptr<Program> program = start(options_for(catalog));
                QVERIFY(program && program->manager->catalog());
                program->manager->install("xx-one");
                QTRY_VERIFY2_WITH_TIMEOUT(
                    program->state() == MapState::Installed && !entry().wanted &&
                        program->region().installed_build == second_build,
                    place + ": " + program->region().problem.text().toLatin1(), long_time);
                QVERIFY2(names() == QStringList("New"), place);
            }
            startAndClean();
            QCOMPARE(names(), QStringList("New"));
            const QStringList files = all("xx-one");
            QVERIFY2(files == installedFiles(build), place + ": " + files.join(' ').toLatin1());
            QStringList top = QDir(m_maps).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot);
            top.removeAll("installed.json.last");
            QVERIFY2(top == QStringList({"installed.json", "xx-one"}), place + ": " + top.join(' ').toLatin1());
            if (is_ready) break;
        }
        qInfo() << steps.size() - 1 << "steps:" << steps;
        /* there are that many, so nobody has forgotten to call the hook */
        QVERIFY(steps.size() > 15);
    }

   private slots:
    void initTestCase() {
        qputenv("LC_ALL", "C");
        QVERIFY(MapFixture::init());
    }
    void init() {
        m_dir = std::make_unique<QTemporaryDir>();
        QVERIFY(m_dir->isValid());
        m_maps = m_dir->filePath("maps");
        m_server = std::make_unique<Server>();
    }
    void cleanup() { m_server.reset(); }

#pragma region Used maps

    /** Without another start of the program, and what isn't used any more is deleted at once */
    void usesEverythingAtOnce() {
        m_server->publish(package("xx-one", first_build));
        const std::unique_ptr<LiveProgram> program = startLive();
        QVERIFY(program);
        QTRY_VERIFY_WITH_TIMEOUT(program->isReady(), long_time);
        MapManager &manager = *program->manager;
        QSignalSpy others(&manager, &MapManager::othersInstalled), swaps(&manager, &MapManager::swapChanged);
        QVERIFY(manager.install("xx-one"));
        QTRY_COMPARE_WITH_TIMEOUT(program->builds(), QStringList("xx-one 2026110101"), long_time);
        QTRY_VERIFY_WITH_TIMEOUT(program->isReady() && program->region().is_used, long_time);
        QCOMPARE(others.size(), 1);
        QCOMPARE_GE(swaps.size(), 3);

        m_server->publish(package("xx-one", second_build));
        m_server->publish(package("xx-two", first_build));
        QVERIFY(load(manager));
        QVERIFY(manager.install("xx-one") && manager.install("xx-two"));
        QTRY_COMPARE_WITH_TIMEOUT(
            program->builds(), QStringList({"xx-one 2026120101", "xx-two 2026110101"}), long_time);
        QTRY_COMPARE_WITH_TIMEOUT(all("xx-one"), installedFiles("2026120101-car"), long_time);
        QTRY_VERIFY_WITH_TIMEOUT(program->isReady(), long_time);
        QTRY_VERIFY_WITH_TIMEOUT(entry().previous.isEmpty() && entry().garbage.isEmpty(), long_time);

        QVERIFY(manager.remove("xx-one"));
        QTRY_COMPARE_WITH_TIMEOUT(program->builds(), QStringList("xx-two 2026110101"), long_time);
        QTRY_VERIFY_WITH_TIMEOUT(!QDir().exists(m_maps + "/xx-one"), long_time);
        QVERIFY(manager.remove("xx-two"));
        QTRY_COMPARE_WITH_TIMEOUT(program->builds(), QStringList(), long_time);
        QTRY_VERIFY_WITH_TIMEOUT(!QDir().exists(m_maps + "/xx-two") && program->isReady(), long_time);
        /* nothing is left to wait for, so nobody sees that the files are looked at */
        QSignalSpy regions(&manager, &MapManager::regionsChanged),
            looks(program->swapper.get(), &MapSwapper::storageChanged);
        const auto isQuiet = [&] {
            for (QSignalSpy *spy : {&swaps, &regions, &looks}) spy->clear();
            QTest::qWait(500);
            return swaps.isEmpty() && regions.isEmpty() && looks.isEmpty();
        };
        QVERIFY(isQuiet() || isQuiet()); /* the last change may still be told */
        QVERIFY(manager.install("xx-one"));
        QTRY_COMPARE_WITH_TIMEOUT(program->builds(), QStringList("xx-one 2026120101"), long_time);
        QTRY_VERIFY_WITH_TIMEOUT(program->isReady(), long_time);
        QVERIFY(program->notices.isEmpty());
    }

    /** The driver needs his route, and after the change he still follows the last one for a while */
    void waitsUntilNobodyUsesTheLastBuild() {
        m_server->publish(package("xx-one", first_build));
        installNow();
        if (QTest::currentTestFailed()) return;
        const std::unique_ptr<LiveProgram> program = startLive();
        QVERIFY(program);
        MapManager &manager = *program->manager;
        std::optional<Map> route = program->maps.all()[0];
        program->obstacle = MapSwapState::Maneuver;
        m_server->publish(package("xx-one", second_build));
        QVERIFY(load(manager) && manager.install("xx-one"));
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state()), int(MapState::Installed), long_time);
        QTRY_COMPARE_WITH_TIMEOUT(int(manager.swap()), int(MapSwapState::Maneuver), long_time);
        QVERIFY(!manager.showsInstalledMaps());
        QVERIFY(!program->region().is_used);
        QTest::qWait(100);
        QCOMPARE(program->builds(), QStringList("xx-one 2026110101"));
        QCOMPARE(entry().previous, QStringList("2026110101-car"));

        program->obstacle = MapSwapState::Done;
        QTRY_COMPARE_WITH_TIMEOUT(program->builds(), QStringList("xx-one 2026120101"), long_time);
        QTRY_COMPARE_WITH_TIMEOUT(entry().garbage, QStringList("2026110101-car"), long_time);
        QTest::qWait(100);
        QVERIFY(QFile::exists(m_maps + "/xx-one/2026110101-car/tiles.pmtiles"));
        route.reset();
        QTRY_COMPARE_WITH_TIMEOUT(all("xx-one"), installedFiles("2026120101-car"), long_time);
        QTRY_VERIFY_WITH_TIMEOUT(program->isReady(), long_time);

        /* the same for a region that isn't wanted any more */
        route = program->maps.all()[0];
        QVERIFY(manager.remove("xx-one"));
        QTRY_COMPARE_WITH_TIMEOUT(program->builds(), QStringList(), long_time);
        QTRY_COMPARE_WITH_TIMEOUT(int(manager.swap()), int(MapSwapState::Done), long_time);
        QTest::qWait(100);
        QVERIFY(QFile::exists(m_maps + "/xx-one/2026120101-car/tiles.pmtiles"));
        QVERIFY(!manager.showsInstalledMaps()); /* its files are still open */
        route.reset();
        QTRY_VERIFY_WITH_TIMEOUT(!QDir().exists(m_maps + "/xx-one"), long_time);
    }

    /** A map at another place has nothing to do with the folder, also if that isn't there (yet) */
    void ignoresMapsAtOtherPlaces() {
        const QString other = m_dir->filePath("other/xx-one/2026110101-car");
        QVERIFY(package("xx-one", first_build).folder.write(other));
        QVERIFY(!QDir().exists(m_maps));
        MapManager manager(m_maps, options());
        manager.setMapsInUse({other});
        QTRY_VERIFY_WITH_TIMEOUT(manager.isLoaded(), long_time);
        QTRY_VERIFY_WITH_TIMEOUT(manager.showsInstalledMaps(), long_time);
    }

    void goesOnWithoutTheCard() {
        const QString card = m_dir->filePath("card");
        QVERIFY(QDir().mkpath(card) && makeLink(card, m_maps));
        m_server->publish(package("xx-one", first_build));
        installNow();
        if (QTest::currentTestFailed()) return;
        const std::unique_ptr<LiveProgram> program = startLive();
        QVERIFY(program);
        QCOMPARE(program->builds().size(), 1);
        for (int i = 0; i < 2; i++) {
            removeLink(m_maps);
            QTRY_COMPARE_WITH_TIMEOUT(program->builds(), QStringList(), long_time);
            QTRY_COMPARE_WITH_TIMEOUT(int(program->manager->problem().failure), int(MapFailure::NoStorage), long_time);
            QTRY_COMPARE_WITH_TIMEOUT(int(program->manager->swap()), int(MapSwapState::Done), long_time);
            QCOMPARE(program->notices.size(), 1);
            QVERIFY(!program->maps.problems().isEmpty());
            QVERIFY(makeLink(card, m_maps));
            QTRY_COMPARE_WITH_TIMEOUT(program->builds(), QStringList("xx-one 2026110101"), long_time);
            QTRY_VERIFY_WITH_TIMEOUT(program->isReady() && !program->manager->problem(), long_time);
            QCOMPARE(int(program->state()), int(MapState::Installed));
            QCOMPARE(program->maps.problems(), QStringList());
        }
        /* it can be changed again, without another start */
        QVERIFY(program->manager->remove("xx-one"));
        QTRY_VERIFY_WITH_TIMEOUT(!QDir().exists(m_maps + "/xx-one"), long_time);
        removeLink(m_maps);
    }

#pragma endregion
#pragma region Installing

    void installsAMap() {
        m_server->publish(package("xx-one", first_build));
        const std::unique_ptr<Program> program = start();
        QVERIFY(program);
        QVERIFY(program->manager->catalog());
        QVERIFY(!QDir().exists(m_maps));
        MapRegion region = program->region();
        QCOMPARE(int(region.state), int(MapState::Available));
        QCOMPARE(region.names["de"], "Land One");
        QCOMPARE(region.build, first_build);
        QVERIFY(region.kinds.front().download > 0);

        QSet<int> states;
        connect(program->manager.get(), &MapManager::regionChanged, this, [&] {
            const MapRegion now = program->region();
            states << int(now.state);
            QVERIFY(now.done >= 0 && now.done <= now.total);
        });
        QSignalSpy installed(program->manager.get(), &MapManager::installed);
        QVERIFY(!program->manager->install("xx-two"));
        QVERIFY(!program->manager->install("xx-one", "all"));
        QVERIFY(program->manager->install("xx-one"));
        QTRY_COMPARE_WITH_TIMEOUT(installed.size(), 1, long_time);
        QCOMPARE(
            states, (QSet<int>{
                        int(MapState::Queued), int(MapState::Downloading), int(MapState::Verifying),
                        int(MapState::Installing), int(MapState::Installed)}));
        QCOMPARE(installed.first()[1].toString(), m_maps + "/xx-one/2026110101-car");
        QCOMPARE(all("xx-one"), installedFiles("2026110101-car"));
        QCOMPARE(read("xx-one/2026110101-car/routing.tar"), PackageFolder().routing);
        QCOMPARE(read("xx-one/2026110101-car/manifest.json.sig").size(), 64);
        region = program->region();
        QCOMPARE(int(region.state), int(MapState::Installed));
        QCOMPARE(region.installed_build, first_build);
        QCOMPARE(region.installed_kind, "car");
        QVERIFY(region.installed_size > 0);
        QVERIFY(!region.is_by_hand && !region.is_foreign);
        /* there is nothing better */
        QVERIFY(!program->manager->install("xx-one"));
        QCOMPARE(names(), QStringList("One"));
        QList<QByteArray> files = requested();
        std::ranges::sort(files);
        QCOMPARE(
            files, (QList<QByteArray>{"manifest.json", "routing-car.tar.zst", "search.sqlite.zst", "tiles.pmtiles"}));
    }

    /** Only what is different is loaded, and the last map stays until the new one was opened */
    void updatesAMap() {
        Package map = package("xx-one", first_build, "Old");
        m_server->publish(map);
        installNow();
        if (QTest::currentTestFailed()) return;
        requested();
        map.folder.set("build", second_build);
        map.folder.search += "more";
        map.pack();
        m_server->publish(map);
        {
            const std::unique_ptr<Program> program = start();
            QVERIFY(program);
            QCOMPARE(int(program->state()), int(MapState::UpdateAvailable));
            QVERIFY(program->manager->install("xx-one"));
            QTRY_COMPARE_WITH_TIMEOUT(int(program->state()), int(MapState::Installed), long_time);
            QCOMPARE(program->region().installed_build, second_build);
            QCOMPARE(requested(), (QList<QByteArray>{"manifest.json", "search.sqlite.zst"}));
            QCOMPARE(entry().active, "2026120101-car");
            QCOMPARE(entry().previous, QStringList("2026110101-car"));
            QVERIFY(QFile::exists(m_maps + "/xx-one/2026110101-car/tiles.pmtiles"));
            /* there is only one file for both */
            QCOMPARE(
                std::filesystem::hard_link_count(
                    QFileInfo(m_maps + "/xx-one/2026120101-car/tiles.pmtiles").filesystemFilePath()),
                2u);
            QCOMPARE(read("xx-one/2026120101-car/search.sqlite"), map.folder.search);
        }
        startAndClean();
        QCOMPARE(all("xx-one"), installedFiles("2026120101-car"));
        QCOMPARE(names(), QStringList("Old"));
    }

    void isKilledWhileItInstalls() {
        m_server->publish(package("xx-one", second_build, "New"));
        killAtEveryStep({}, "2026120101-car");
    }
    void isKilledWhileItUpdates() {
        Package map = package("xx-one", first_build, "Old");
        m_server->publish(map);
        installNow();
        if (QTest::currentTestFailed()) return;
        PackageFolder next("xx-one", "New", second_build);
        next.search += "more";
        m_server->publish(Package(next));
        killAtEveryStep({"Old"}, "2026120101-car");
    }
    void isKilledWhileItDeletesTheLastBuild() {
        m_server->publish(package("xx-one", first_build, "Old"));
        installNow();
        m_server->publish(package("xx-one", second_build, "New"));
        if (!QTest::currentTestFailed()) installNow();
        if (QTest::currentTestFailed()) return;
        QCOMPARE(entry().previous.size(), 1);
        killAtEveryStep({"New"}, "2026120101-car");
    }

    void goesOnAfterARestart() {
        m_server->publish(package("xx-one", first_build));
        m_server->http.answers = {{}, {}, {}, {.silent_after = 100}};
        {
            const std::unique_ptr<Program> program = start();
            QVERIFY(program && program->manager->install("xx-one"));
            QTRY_COMPARE_WITH_TIMEOUT(m_server->http.requests.size(), 4, long_time);
            QCOMPARE(int(program->state()), int(MapState::Downloading));
        }
        QVERIFY(entry().wanted);
        /* the catalog isn't needed for that, and nobody has to do anything */
        MapManagerOptions offline = options_for({});
        const Program program(m_maps, offline);
        QTRY_COMPARE_WITH_TIMEOUT(int(program.state()), int(MapState::Installed), long_time);
        QCOMPARE(all("xx-one"), installedFiles("2026110101-car"));
    }

    void oneAfterTheOther() {
        for (const char *region : {"xx-one", "xx-two", "xx-three"})
            m_server->publish(package(region, first_build, region));
        m_server->http.answers = {{}, {}, {.silent_after = 10}};
        std::unique_ptr<Program> program = start();
        QVERIFY(program);
        MapManager &manager = *program->manager;
        QVERIFY(manager.install("xx-one") && manager.install("xx-two") && manager.install("xx-three"));
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state("xx-one")), int(MapState::Downloading), long_time);
        QTRY_COMPARE_WITH_TIMEOUT(m_server->http.requests.size(), 3, long_time);
        QCOMPARE(int(program->state("xx-two")), int(MapState::Queued));
        QCOMPARE(int(program->state("xx-three")), int(MapState::Queued));

        /* the others don't wait for one that is paused */
        manager.pause("xx-two");
        manager.pause("xx-one");
        QCOMPARE(int(program->state("xx-one")), int(MapState::Paused));
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state("xx-three")), int(MapState::Installed), long_time);
        QCOMPARE(int(program->state("xx-one")), int(MapState::Paused));
        QCOMPARE(int(program->state("xx-two")), int(MapState::Paused));

        /* it is still paused after a restart */
        program.reset();
        program = start();
        QVERIFY(program);
        QCOMPARE(int(program->state("xx-one")), int(MapState::Paused));
        QVERIFY(!all("xx-one").isEmpty());
        program->manager->cancel("xx-one");
        QCOMPARE(int(program->state("xx-one")), int(MapState::Available));
        QTRY_VERIFY_WITH_TIMEOUT(!QDir().exists(m_maps + "/xx-one"), long_time);
        program->manager->resume("xx-two");
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state("xx-two")), int(MapState::Installed), long_time);
        QCOMPARE(names(), (QStringList{"xx-three", "xx-two"}));
    }

    void canBeCancelledAtAnyTime() {
        Package map = package("xx-one", first_build);
        map.folder.routing.append(QByteArray(20'000'000, 'r'));
        map.pack();
        m_server->publish(map);
        const std::unique_ptr<Program> program = start();
        QVERIFY(program);
        MapManager &manager = *program->manager;
        for (const MapState state :
             {MapState::Queued, MapState::Downloading, MapState::Verifying, MapState::Installing}) {
            for (const bool pauses : {true, false}) {
                bool is_reached = false;
                const auto connection = connect(&manager, &MapManager::regionChanged, this, [&] {
                    if (is_reached || program->state() != state) return;
                    is_reached = true;
                    pauses ? manager.pause("xx-one") : manager.cancel("xx-one");
                });
                QVERIFY(manager.install("xx-one"));
                QTRY_VERIFY_WITH_TIMEOUT(is_reached, long_time);
                disconnect(connection);
                QVERIFY(program->state() == (pauses ? MapState::Paused : MapState::Available));
                manager.cancel("xx-one");
                /* Several times, because it can be written later that there was something at all */
                int times = 0;
                QVERIFY(QTest::qWaitFor(
                    [&] {
                        times = !QDir().exists(m_maps + "/xx-one") && entry().isEmpty() ? times + 1 : 0;
                        return times > 5;
                    },
                    long_time));
            }
        }
        QVERIFY(manager.install("xx-one"));
        manager.pause("xx-one");
        manager.resume("xx-one");
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state()), int(MapState::Installed), long_time);
        QTRY_COMPARE_WITH_TIMEOUT(all("xx-one"), installedFiles("2026110101-car"), long_time);
    }

    /** A map of the last day isn't on the server any more, but a newer one is */
    void takesTheNewestBuild() {
        m_server->publish(package("xx-one", first_build));
        m_server->http.answers = {{}, {}, {.status = 404}};
        const std::unique_ptr<Program> program = start();
        QVERIFY(program && program->manager->install("xx-one"));
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state()), int(MapState::Failed), long_time);
        QCOMPARE(int(program->failure()), int(MapFailure::Download));
        QCOMPARE(int(program->region().problem.download), int(DownloadFailure::NotFound));
        m_server->publish(package("xx-one", second_build));
        program->manager->loadCatalog();
        QTRY_VERIFY_WITH_TIMEOUT(!program->manager->isLoadingCatalog(), long_time);
        program->manager->resume("xx-one");
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state()), int(MapState::Installed), long_time);
        QTRY_COMPARE_WITH_TIMEOUT(all("xx-one"), installedFiles("2026120101-car"), long_time);
    }

    /** The maker has corrected something without another number */
    void takesTheSameBuildAgain() {
        m_server->publish(package("xx-one", first_build, "Old"));
        const std::unique_ptr<Program> program = start();
        QVERIFY(program);
        m_server->http.answers = {{.status = 404}};
        QVERIFY(program->manager->install("xx-one"));
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state()), int(MapState::Failed), long_time);
        m_server->publish(package("xx-one", first_build, "New"));
        QVERIFY(load(*program->manager));
        program->manager->resume("xx-one");
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state()), int(MapState::Installed), long_time);
        QCOMPARE(names(), QStringList("New"));
    }

    /** Without a network nothing else would happen for ever */
    void saysWhyTheManifestWaits() {
        m_server->publish(package("xx-one", first_build));
        MapManagerOptions slow = options();
        slow.downloads.first_delay = slow.downloads.longest_delay = std::chrono::hours(1);
        const std::unique_ptr<Program> program = start(slow);
        QVERIFY(program);
        requested();
        m_server->http.answers = {{.status = 503}};
        QVERIFY(program->manager->install("xx-one"));
        QTRY_COMPARE_WITH_TIMEOUT(int(program->failure()), int(MapFailure::Download), long_time);
        QCOMPARE(int(program->state()), int(MapState::Downloading));
        QVERIFY(program->region().problem.download != DownloadFailure::None);
        QVERIFY(!program->region().problem.text().isEmpty());
        QCOMPARE(requested().size(), 1);
        program->manager->resume("xx-one");
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state()), int(MapState::Installed), long_time);
        QVERIFY(!program->region().problem);
    }

    /** It can be too late for that. Then the new map is there, and everybody knows it. */
    void isStoppedInTheLastStep_data() {
        QTest::addColumn<QByteArray>("step");
        QTest::addColumn<bool>("pauses");
        for (const char *step :
             {"open the new map", "flush the folder", "rename the folder", "flush the folder of the region",
              "write the list", "use the new list", "after the list"}) {
            QTest::addRow("%s, pause", step) << QByteArray(step) << true;
            QTest::addRow("%s, cancel", step) << QByteArray(step) << false;
        }
    }
    void isStoppedInTheLastStep() {
        QFETCH(const QByteArray, step);
        QFETCH(const bool, pauses);
        m_server->publish(package("xx-one", first_build, "Old"));
        installNow();
        if (QTest::currentTestFailed()) return;
        m_server->publish(package("xx-one", second_build, "New"));
        MapManager *manager = nullptr;
        std::atomic<bool> is_last = false, is_stopped = false;
        MapManagerOptions watched = options();
        watched.store.at_step = [&](const char *name) {
            if (name == QByteArray("open the new map")) is_last = true;
            if (!is_last || name != step || is_stopped.exchange(true)) return;
            QMetaObject::invokeMethod(
                manager, [&] { pauses ? manager->pause("xx-one") : manager->cancel("xx-one"); },
                Qt::BlockingQueuedConnection);
        };
        const std::unique_ptr<Program> program = start(watched);
        QVERIFY(program);
        manager = program->manager.get();
        QSignalSpy installed(manager, &MapManager::installed);
        QVERIFY(manager->install("xx-one"));
        QTRY_VERIFY_WITH_TIMEOUT(is_stopped, long_time);
        /* what is shown is what is on the disk, as soon as nothing changes any more */
        int times = 0;
        const auto isSettled = [&] {
            const bool is_new = entry().active == "2026120101-car";
            const MapRegion region = program->region();
            const MapState expected = is_new                     ? MapState::Installed
                                      : pauses && entry().wanted ? MapState::Paused
                                                                 : MapState::UpdateAvailable;
            const bool fits = region.state == expected && installed.size() == (is_new ? 1 : 0) &&
                              region.installed_build == (is_new ? second_build : first_build);
            times = fits ? times + 1 : 0;
            return times > 5;
        };
        QVERIFY2(
            QTest::qWaitFor(isSettled, long_time), qPrintable(QString("state %1, active %2, %3 signals")
                                                                  .arg(int(program->state()))
                                                                  .arg(entry().active)
                                                                  .arg(installed.size())));
        if (step.contains("list")) QCOMPARE(entry().active, "2026120101-car");
        /* and it can go on in any case */
        if (entry().active != "2026120101-car") {
            pauses ? manager->resume("xx-one") : void(manager->install("xx-one"));
            QTRY_COMPARE_WITH_TIMEOUT(program->region().installed_build, second_build, long_time);
        }
        QCOMPARE(names(), QStringList("New"));
    }

#pragma endregion
#pragma region Wrong files

    void refusesWrongPackages_data() {
        QTest::addColumn<QString>("path");
        QTest::addColumn<QJsonValue>("value");
        QTest::addColumn<MapFailure>("failure");
        QTest::newRow("another region") << "region" << QJsonValue("xx-three") << MapFailure::Damaged;
        QTest::newRow("another build") << "build" << QJsonValue(second_build) << MapFailure::Damaged;
        QTest::newRow("too new") << "version" << QJsonValue("2.0") << MapFailure::NotUsable;
        QTest::newRow("a path") << "parts.1.installed.name" << QJsonValue("../../x") << MapFailure::NotUsable;
        QTest::newRow("another content than promised")
            << "parts.1.installed.sha256" << QJsonValue(QString(64, 'a')) << MapFailure::Damaged;
        QTest::newRow("more than promised") << "parts.1.installed.size" << QJsonValue(100) << MapFailure::Damaged;
        QTest::newRow("less than promised") << "parts.1.installed.size" << QJsonValue(150) << MapFailure::Damaged;
        QTest::newRow("more bytes to load") << "parts.1.download.size" << QJsonValue(5000) << MapFailure::Download;
        QTest::newRow("another file to load")
            << "parts.1.download.sha256" << QJsonValue(QString(64, 'a')) << MapFailure::Download;
        QTest::newRow("more space than there is")
            << "parts.1.installed.size" << QJsonValue(64e9) << MapFailure::NoSpace;
    }
    void refusesWrongPackages() {
        QFETCH(const QString, path);
        QFETCH(const QJsonValue, value);
        QFETCH(const MapFailure, failure);
        m_server->publish(package("xx-one", first_build, "Old"));
        Package map = package("xx-two", first_build, "Two");
        installNow();
        if (QTest::currentTestFailed()) return;
        const QJsonObject good = map.entry(&m_server->key);
        map.folder.set(path, value);
        m_server->publish(map);
        /* the catalog says something else than the package */
        QJsonObject wrong = map.entry(&m_server->key);
        for (const char *field : {"region", "build", "kinds"}) wrong[field] = good[field];
        m_server->http.files["/maps/xx-two-2026110101/manifest.json"] = map.manifest();
        QJsonObject manifest = wrong["manifest"].toObject();
        manifest["url"] = "xx-two-2026110101/manifest.json";
        wrong["manifest"] = manifest;
        for (const auto &[name, data] : map.files) m_server->http.files["/maps/xx-two-2026110101/" + name] = data;
        m_server->regions = {QJsonValue(wrong)};
        m_server->writeCatalog();

        MapManagerOptions limited = options();
        limited.store.free_space = [] { return qint64(10'000'000'000); };
        const std::unique_ptr<Program> program = start(limited);
        QVERIFY(program && program->manager->install("xx-two"));
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state("xx-two")), int(MapState::Failed), long_time);
        QCOMPARE(int(program->failure("xx-two")), int(failure));
        QVERIFY(!program->region("xx-two").problem.text().isEmpty());
        QVERIFY(!QDir().exists(m_maps + "/xx-two/2026110101-car"));
        QCOMPARE(names(), QStringList("Old"));
        program->manager->cancel("xx-two");
        QTRY_VERIFY_WITH_TIMEOUT(!QDir().exists(m_maps + "/xx-two"), long_time);
    }

    /** An update that takes something away is worse than none */
    void keepsAMapThatHasMore() {
        if (!RegionPackageReader::current().normaliser) QSKIP("This Navit can't search in packages");
        m_server->publish(package("xx-one", first_build, "Old"));
        installNow();
        if (QTest::currentTestFailed()) return;
        Package map = package("xx-one", second_build, "New");
        map.folder.set("parts.1.normaliser", 99);
        m_server->publish(map);
        const std::unique_ptr<Program> program = start();
        QVERIFY(program && program->manager->install("xx-one"));
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state()), int(MapState::Failed), long_time);
        QCOMPARE(int(program->failure()), int(MapFailure::LessThanNow));
        QCOMPARE(program->region().installed_build, first_build);
        QCOMPARE(names(), QStringList("Old"));
    }

#pragma endregion
#pragma region Who has made it

    void asksForOtherMakers() {
        m_server->key = Key::example(2);
        m_server->is_known = false;
        Package map = package("xx-one", first_build, "Old");
        map.folder.set("maker", "Somebody");
        m_server->publish(map);
        const std::unique_ptr<Program> program = start();
        QVERIFY(program);
        MapManager &manager = *program->manager;
        QVERIFY(!manager.catalog());
        QVERIFY(manager.catalogQuestion());
        QCOMPARE(manager.catalogQuestion()->maker, "Testers");
        QCOMPARE(manager.catalogQuestion()->key, Key::example(2).open.toHex());
        manager.answerCatalog(false);
        QVERIFY(!manager.catalog() && !manager.catalogQuestion());
        QVERIFY(load(manager));
        manager.answerCatalog(true);
        QVERIFY(manager.catalog());

        /* the maps of the same maker are accepted together with the list */
        QVERIFY(manager.install("xx-one"));
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state()), int(MapState::Installed), long_time);
        QCOMPARE(read("xx-one/2026110101-car/manifest.json.pub"), Key::example(2).open);
        QVERIFY(program->region().is_foreign);
        QCOMPARE(program->region().maker, "Somebody");
        /* so that an update doesn't ask without this list either */
        QCOMPARE(entry().accepted.key, Key::example(2).open.toHex());

        /* but not a map of somebody else in it, and it isn't loaded before the answer */
        Package other = package("xx-two", first_build, "Two");
        const Key third = Key::example(3);
        m_server->publish(other);
        m_server->regions.removeLast();
        m_server->regions.append(other.entry(&third, false));
        m_server->writeCatalog();
        QVERIFY(load(manager));
        QVERIFY(!manager.catalogQuestion());
        QSignalSpy asked(&manager, &MapManager::questionAsked);
        requested();
        QVERIFY(manager.install("xx-two"));
        QTRY_COMPARE_WITH_TIMEOUT(asked.size(), 1, long_time);
        QCOMPARE(int(program->state("xx-two")), int(MapState::Asking));
        QCOMPARE(manager.question("xx-two")->key, third.open.toHex());
        QVERIFY(!manager.question("xx-two")->was_other);
        QCOMPARE(requested(), QList<QByteArray>{"manifest.json"});
        manager.answer("xx-two", false);
        QCOMPARE(int(program->state("xx-two")), int(MapState::Available));
        QTRY_VERIFY_WITH_TIMEOUT(!QDir().exists(m_maps + "/xx-two"), long_time);

        QVERIFY(manager.install("xx-two"));
        QTRY_COMPARE_WITH_TIMEOUT(asked.size(), 2, long_time);
        manager.answer("xx-two", true);
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state("xx-two")), int(MapState::Installed), long_time);
        QVERIFY(program->region("xx-two").is_foreign);
        QCOMPARE(entry("xx-two").accepted.key, third.open.toHex());

        /* an update with the same key doesn't ask again */
        other.folder.set("build", second_build);
        m_server->publish(other);
        m_server->regions.removeLast();
        m_server->regions.append(other.entry(&third, false));
        m_server->writeCatalog();
        QVERIFY(load(manager));
        QVERIFY(manager.install("xx-two"));
        QTRY_COMPARE_WITH_TIMEOUT(program->region("xx-two").installed_build, second_build, long_time);
        QCOMPARE(asked.size(), 2);
    }

    /** The answer is about the new map. The one before it is still from Navit. */
    void answersOnlyForTheNewMap() {
        m_server->publish(package("xx-one", first_build, "Old"));
        installNow();
        if (QTest::currentTestFailed()) return;
        Package map = package("xx-one", second_build, "New");
        map.folder.set("maker", "Somebody");
        m_server->publish(map);
        const Key other = Key::example(2);
        m_server->regions = {QJsonValue(map.entry(&other, false))};
        m_server->writeCatalog();
        std::unique_ptr<Program> program = start();
        QVERIFY(program);
        QSignalSpy asked(program->manager.get(), &MapManager::questionAsked);
        for (int i = 1; i <= 2; i++) {
            QVERIFY(program->manager->install("xx-one"));
            QTRY_COMPARE_WITH_TIMEOUT(asked.size(), i, long_time);
            QCOMPARE(program->manager->question("xx-one")->maker, "Somebody");
            /* the rest doesn't come */
            m_server->http.usual.silent_after = 10;
            program->manager->answer("xx-one", true);
            QVERIFY(!program->region().is_foreign);
            if (i == 2) break;
            program->manager->cancel("xx-one");
            QVERIFY(!program->region().is_foreign && program->region().maker.isEmpty());
            QTRY_VERIFY_WITH_TIMEOUT(!QDir().exists(m_maps + "/xx-one/2026120101-car.part"), long_time);
            QVERIFY(entry().accepted.isEmpty());
            m_server->http.usual = {};
        }
        /* the answer is known after a restart, and then it counts for this maker */
        QTRY_VERIFY_WITH_TIMEOUT(entry().wanted && entry().wanted->is_accepted, long_time);
        program.reset();
        m_server->http.usual = {};
        program = start();
        QVERIFY(program);
        QTRY_COMPARE_WITH_TIMEOUT(program->region().installed_build, second_build, long_time);
        QVERIFY(program->region().is_foreign && !program->manager->question("xx-one"));
        QCOMPARE(program->region().maker, "Somebody");
        QCOMPARE(entry().accepted.key, other.open.toHex());
    }

    void asksForEachMapWithoutASignature() {
        m_server->is_signed = false;
        const std::unique_ptr<Program> program = [&] {
            m_server->publish(package("xx-one", first_build));
            return start();
        }();
        QVERIFY(program);
        MapManager &manager = *program->manager;
        QSignalSpy asked(&manager, &MapManager::questionAsked);
        for (int i = 1; i <= 2; i++) {
            QVERIFY(manager.install("xx-one"));
            QTRY_COMPARE_WITH_TIMEOUT(asked.size(), i, long_time);
            QVERIFY(manager.question("xx-one")->key.isEmpty());
            manager.answer("xx-one", true);
            const qint64 build = i == 1 ? first_build : second_build;
            QTRY_COMPARE_WITH_TIMEOUT(program->region().installed_build, build, long_time);
            QVERIFY(program->region().is_foreign);
            m_server->publish(package("xx-one", second_build));
            manager.loadCatalog();
            QTRY_VERIFY_WITH_TIMEOUT(!manager.isLoadingCatalog(), long_time);
        }
        /* one of Navit again: no question, and no note */
        m_server->is_signed = true;
        m_server->publish(package("xx-one", second_build + 1));
        manager.loadCatalog();
        QTRY_VERIFY_WITH_TIMEOUT(!manager.isLoadingCatalog(), long_time);
        QVERIFY(manager.install("xx-one"));
        QTRY_COMPARE_WITH_TIMEOUT(program->region().installed_build, second_build + 1, long_time);
        QVERIFY(!program->region().is_foreign);
        QCOMPARE(asked.size(), 2);
    }

    void refusesAWrongSignature() {
        const Package map = package("xx-one", first_build);
        m_server->publish(map);
        for (const bool has_key : {false, true}) {
            /* the right key, but for another file */
            const Key key = Key::example(has_key ? 2 : 1);
            QJsonObject entry = map.entry(&key, !has_key), manifest = entry["manifest"].toObject();
            manifest["signature"] = QString::fromLatin1(key.sign("something else").toHex());
            entry["manifest"] = manifest;
            m_server->regions = {QJsonValue(entry)};
            m_server->writeCatalog();
            const std::unique_ptr<Program> program = start();
            QVERIFY(program && program->manager->install("xx-one"));
            QTRY_COMPARE_WITH_TIMEOUT(int(program->state()), int(MapState::Failed), long_time);
            QCOMPARE(int(program->failure()), int(MapFailure::WrongSignature));
            program->manager->cancel("xx-one");
            QTRY_VERIFY_WITH_TIMEOUT(!QDir().exists(m_maps + "/xx-one"), long_time);
        }
    }

    /** What the program does without the options of the tests */
    void navitTrustsNobodyYet() {
        m_server->publish(package("xx-one", first_build));
        MapManagerOptions normal = options();
        normal.store.keys.clear();
        const std::unique_ptr<Program> program = start(normal);
        QVERIFY(program);
        QVERIFY(!program->manager->catalog() && !program->manager->catalogQuestion());
        QCOMPARE(int(program->manager->catalogProblem().failure), int(MapFailure::WrongSignature));
    }

#pragma endregion
#pragma region Catalog

    void keepsTheLastCatalog() {
        m_server->publish(package("xx-one", first_build));
        QVERIFY(start()->manager->catalog());
        m_server->http.files.clear();
        m_server->http.files["/nothing"] = "";
        std::unique_ptr<Program> program = start();
        QVERIFY(program);
        QCOMPARE(int(program->manager->catalogProblem().download), int(DownloadFailure::NotFound));
        QVERIFY(!program->manager->catalogProblem().text().isEmpty());
        QVERIFY(program->manager->catalog());
        QCOMPARE(int(program->state()), int(MapState::Available));

        /* it isn't the one of another address */
        MapManagerOptions other = options();
        other.catalog.setPath("/other/catalog.json");
        QVERIFY(!start(other)->manager->catalog());
        /* and somebody could have changed it */
        QFile file(options().catalog_file);
        QVERIFY(file.open(QIODevice::ReadWrite));
        QJsonObject json = QJsonDocument::fromJson(file.readAll()).object();
        QByteArray content = QByteArray::fromBase64(json["catalog"].toString().toLatin1());
        json["catalog"] = QString::fromLatin1(content.replace("Testers", "testers").toBase64());
        QVERIFY(file.resize(0) && file.seek(0) && file.write(QJsonDocument(json).toJson()) > 0);
        file.close();
        QVERIFY(!start()->manager->catalog());
    }

    void refusesOldAndWrongCatalogs() {
        m_server->publish(package("xx-one", first_build));
        m_server->publish(package("xx-one", second_build));
        const std::unique_ptr<Program> program = start();
        QVERIFY(program);
        MapManager &manager = *program->manager;
        const auto load = [&](bool accepts_older = false) {
            manager.loadCatalog(accepts_older);
            return QTest::qWaitFor([&] { return !manager.isLoadingCatalog(); }, long_time);
        };
        QCOMPARE(manager.catalog()->number, 2);
        /* the same one again is fine */
        QVERIFY(load());
        QVERIFY(!manager.catalogProblem());
        m_server->number = 0;
        m_server->publish(package("xx-one", first_build));
        QVERIFY(load());
        QCOMPARE(int(manager.catalogProblem().failure), int(MapFailure::Older));
        QCOMPARE(manager.catalog()->number, 2);
        /* only the user can want that */
        QVERIFY(load(true));
        QVERIFY(!manager.catalogProblem());
        QCOMPARE(manager.catalog()->number, 1);

        m_server->http.files.remove("/maps/catalog.json.sig");
        QVERIFY(load());
        QCOMPARE(int(manager.catalogProblem().failure), int(MapFailure::Unsigned));
        m_server->http.files["/maps/catalog.json.sig"] = "short";
        QVERIFY(load());
        QCOMPARE(int(manager.catalogProblem().failure), int(MapFailure::WrongSignature));
        m_server->setCatalog("{}");
        QVERIFY(load());
        QCOMPARE(int(manager.catalogProblem().failure), int(MapFailure::NotUsable));
        m_server->setCatalog(QByteArray(MapCatalog::max_size + 1, ' '));
        QVERIFY(load());
        QCOMPARE(int(manager.catalogProblem().download), int(DownloadFailure::WrongFile));
        QCOMPARE(manager.catalog()->number, 1);
    }

    /** Nobody wants a program that asks a server although nothing is set */
    void loadsNothingWithoutAnAddress() {
        QVERIFY(package("xx-one", first_build).folder.write(m_maps + "/xx-one/2026110101-car"));
        const Program program(m_maps, options_for({}));
        program.manager->loadCatalog();
        QVERIFY(!program.manager->isLoadingCatalog());
        QTRY_VERIFY_WITH_TIMEOUT(program.manager->isLoaded(), long_time);
        QCOMPARE(program.manager->regions().size(), 1u);
        const MapRegion region = program.region();
        QCOMPARE(int(region.state), int(MapState::Installed));
        QVERIFY(region.is_by_hand);
        QVERIFY(!program.manager->install("xx-one"));
        QTest::qWait(100);
        QVERIFY(m_server->http.requests.isEmpty());
        /* nothing was written to the folder either */
        QCOMPARE(QDir(m_maps).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot), QStringList("xx-one"));
    }

#pragma endregion
#pragma region Deleting

    void removesAMap() {
        m_server->publish(package("xx-one", first_build));
        installNow();
        if (QTest::currentTestFailed()) return;
        {
            /* it is open now, so its files stay until the next start */
            const std::unique_ptr<Program> program = start();
            QVERIFY(program && program->manager->remove("xx-one"));
            QCOMPARE(int(program->state()), int(MapState::Available));
            QTRY_COMPARE_WITH_TIMEOUT(entry().garbage, QStringList("2026110101-car"), long_time);
            QCOMPARE(all("xx-one"), installedFiles("2026110101-car"));
        }
        QCOMPARE(names(), QStringList());
        {
            const std::unique_ptr<Program> program = start();
            QVERIFY(program);
            QTRY_VERIFY_WITH_TIMEOUT(!QDir().exists(m_maps + "/xx-one"), long_time);
            QCOMPARE(int(program->state()), int(MapState::Available));
            /* one that isn't open is deleted at once */
            QVERIFY(program->manager->install("xx-one"));
            QTRY_COMPARE_WITH_TIMEOUT(int(program->state()), int(MapState::Installed), long_time);
            QVERIFY(program->manager->remove("xx-one"));
            QTRY_VERIFY_WITH_TIMEOUT(!QDir().exists(m_maps + "/xx-one"), long_time);
            QVERIFY(!program->manager->remove("xx-one"));
            QVERIFY(!program->manager->remove("../maps"));
        }
        QVERIFY(QDir().exists(m_maps));
    }

    /** What the user has put there is used, but it isn't changed */
    void leavesMapsOfTheUser() {
        const QString by_hand = m_maps + "/xx-one/2026110101-car", more = m_maps + "/xx-one/2026100101-car.part";
        QVERIFY(package("xx-one", first_build, "Mine").folder.write(by_hand));
        QVERIFY(QDir().mkpath(more));
        QVERIFY(QDir().mkpath(m_maps + "/xx-one/2026090101-car.old"));
        const QStringList before = all("xx-one");
        m_server->publish(package("xx-one", first_build, "Same"));
        {
            const std::unique_ptr<Program> program = start();
            QVERIFY(program);
            QVERIFY(program->region().is_by_hand);
            QVERIFY(!program->manager->remove("xx-one"));
            QVERIFY(!program->manager->install("xx-one"));
            m_server->publish(package("xx-one", second_build, "New"));
            program->manager->loadCatalog();
            QTRY_COMPARE_WITH_TIMEOUT(int(program->state()), int(MapState::UpdateAvailable), long_time);
            QVERIFY(program->manager->install("xx-one"));
            QTRY_COMPARE_WITH_TIMEOUT(int(program->state()), int(MapState::Installed), long_time);
            QVERIFY(!program->region().is_by_hand);
        }
        QCOMPARE(names(), QStringList("New"));
        startAndClean();
        QStringList expected = before + installedFiles("2026120101-car");
        expected.sort();
        QCOMPARE(all("xx-one"), expected);
        {
            const std::unique_ptr<Program> program = start();
            QVERIFY(program && program->manager->remove("xx-one"));
        }
        QCOMPARE(names(), QStringList("Mine"));
        QVERIFY(start());
        QTRY_VERIFY_WITH_TIMEOUT(entry().isEmpty(), long_time);
    }

    void neverDeletesBehindALink_data() {
        QTest::addColumn<QString>("link");
        QTest::newRow("the folder of the region") << "xx-one";
        QTest::newRow("the build") << "xx-one/2026110101-car";
        QTest::newRow("a build that is being deleted") << "xx-one/2026110101-car.old";
        QTest::newRow("a build that isn't ready") << "xx-one/2026110101-car.part";
    }
    void neverDeletesBehindALink() {
        QFETCH(const QString, link);
        const QString other = m_dir->filePath("other");
        QVERIFY(package("xx-one", first_build).folder.write(other));
        QVERIFY(package("xx-one", first_build).folder.write(other + "/2026110101-car"));
        const QString name = m_maps + '/' + link;
        QVERIFY(QDir().mkpath(QFileInfo(name).path()));
        QVERIFY(makeLink(other, name));
        QVERIFY(VectorMap::Archive::writeFile(
            m_maps + "/installed.json",
            QJsonDocument(
                QJsonObject{
                    {"version", 1},
                    {"regions", QJsonObject{{"xx-one", QJsonObject{{"garbage", QJsonArray{"2026110101-car"}}}}}}})
                .toJson()));
        const Program program(m_maps, options_for({}));
        QTRY_VERIFY_WITH_TIMEOUT(entry().isEmpty(), long_time);
        QVERIFY(QFileInfo::exists(name + "/manifest.json"));
        for (const char *file : {"/manifest.json", "/tiles.pmtiles", "/2026110101-car/tiles.pmtiles"})
            QVERIFY2(QFile::exists(other + file), file);
        removeLink(name);
    }

    void installsNothingBehindALink() {
        const QString other = m_dir->filePath("other");
        QVERIFY(QDir().mkpath(other) && QDir().mkpath(m_maps));
        QVERIFY(makeLink(other, m_maps + "/xx-one"));
        m_server->publish(package("xx-one", first_build));
        const std::unique_ptr<Program> program = start();
        QVERIFY(program && program->manager->install("xx-one"));
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state()), int(MapState::Failed), long_time);
        QCOMPARE(int(program->failure()), int(MapFailure::UnsafeFolder));
        QVERIFY(QDir(other).isEmpty());
        removeLink(m_maps + "/xx-one");
    }

    void leavesFilesOfOthers() {
        m_server->publish(package("xx-one", first_build));
        installNow();
        if (QTest::currentTestFailed()) return;
        const QString folder = m_maps + "/xx-one/2026110101-car";
        QVERIFY(VectorMap::Archive::writeFile(folder + "/notes.txt", "mine"));
        QVERIFY(QDir().mkpath(folder + "/photos"));
        {
            const std::unique_ptr<Program> program = start(options());
            QVERIFY(program && program->manager->remove("xx-one"));
        }
        QVERIFY(start());
        const std::unique_ptr<Program> program = start();
        QTRY_VERIFY_WITH_TIMEOUT(entry().isEmpty(), long_time);
        QCOMPARE(
            all("xx-one"),
            (QStringList{"2026110101-car.old", "2026110101-car.old/notes.txt", "2026110101-car.old/photos"}));
    }

#pragma endregion
#pragma region Disk

    void saysHowMuchSpaceIsMissing() {
        m_server->publish(package("xx-one", first_build));
        qint64 available = 1000;
        MapManagerOptions limited = options();
        limited.store.reserve = 100'000'000;
        limited.store.free_space = [&] { return available; };
        const std::unique_ptr<Program> program = start(limited);
        QVERIFY(program && program->manager->install("xx-one"));
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state()), int(MapState::Failed), long_time);
        QCOMPARE(int(program->failure()), int(MapFailure::NoSpace));
        const qint64 missing = program->region().problem.missing;
        QVERIFY(missing > 100'000'000 && missing < 101'000'000);
        QVERIFY(program->region().problem.text().contains("101 MB"));
        QCOMPARE(requested(), QList<QByteArray>{"manifest.json"});
        /* exactly that much is enough */
        available += missing;
        program->manager->resume("xx-one");
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state()), int(MapState::Installed), long_time);
    }

    /** After the last step nothing is wanted any more, but it takes a moment to find the new map. Nobody should see
     * that there is none. */
    void isInstallingUntilTheMapIsFound() {
        m_server->publish(package("xx-one", first_build));
        std::atomic<bool> is_last = false, is_waiting = false;
        QSemaphore goes_on;
        MapManagerOptions slow = options();
        slow.store.at_step = [&](const char *step) {
            if (step == QByteArray("open the new map")) is_last = true;
            if (is_last && step == QByteArray("after the list") && !is_waiting.exchange(true)) goes_on.acquire();
        };
        const std::unique_ptr<Program> program = start(slow);
        QVERIFY(program);
        const auto end = qScopeGuard([&] { goes_on.release(); });
        QVERIFY(program->manager->install("xx-one"));
        QTRY_VERIFY_WITH_TIMEOUT(is_waiting, long_time);
        QVERIFY(!entry().wanted && !entry().active.isEmpty());
        const MapRegion region = program->region();
        QCOMPARE(int(region.state), int(MapState::Installing));
        QCOMPARE(region.installed_build, 0);
        QVERIFY(region.is_wanted);
        QCOMPARE(region.names.at("en"), "One");
        goes_on.release();
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state()), int(MapState::Installed), long_time);
        QVERIFY(!program->region().is_wanted);
    }

    /** Before anything is loaded, so that nobody has to try it */
    void knowsWhatDoesNotFit() {
        m_server->publish(package("xx-one", first_build));
        m_server->publish(package("xx-two", first_build));
        qint64 available = 0;
        MapManagerOptions limited = options();
        limited.store.reserve = 1000;
        limited.store.free_space = [&] { return available; };
        const std::unique_ptr<Program> program = start(limited);
        QVERIFY(program);
        MapManager &manager = *program->manager;
        const auto measure = [&] {
            manager.measureSpace();
            return QTest::qWaitFor([&] { return manager.freeSpace() == available; }, long_time);
        };
        const auto missing = [&](const char *id) {
            return MapManager::missingSpace(program->region(id), manager.availableSpace());
        };
        /* nobody knows it yet */
        QCOMPARE(manager.freeSpace(), -1);
        QCOMPARE(missing("xx-one"), 0);
        const MapRegion region = program->region();
        QVERIFY(region.can_install && !region.is_wanted && region.new_download > 0 && region.new_size > 0);
        const qint64 needed = std::max(region.new_size, region.new_download) + 1000;
        QVERIFY(measure());
        QCOMPARE(missing("xx-one"), needed);
        available = needed - 7;
        QVERIFY(measure());
        QCOMPARE(missing("xx-one"), 7);
        available = needed;
        QVERIFY(measure());
        QCOMPARE(missing("xx-one"), 0);
        QCOMPARE(missing("xx-none"), 0);

        /* one that waits gets its space first */
        m_server->http.usual.silent_after = 10;
        QVERIFY(manager.install("xx-two"));
        QTRY_VERIFY_WITH_TIMEOUT(program->region("xx-two").is_wanted, long_time);
        QVERIFY(missing("xx-one") > 0);
        m_server->http.usual.silent_after = -1;
        manager.cancel("xx-two");
        QTRY_VERIFY_WITH_TIMEOUT(!program->region("xx-two").is_wanted, long_time);
        QCOMPARE(program->region("xx-two").loaded, 0);

        /* what it has loaded isn't free any more, and doesn't have to fit a second time */
        constexpr qint64 loaded = 200;
        const qint64 both = needed + region.new_size - 100;
        available = both;
        QVERIFY(measure());
        m_server->http.answers = {{}, {.silent_after = loaded}};
        QVERIFY(manager.install("xx-two"));
        QTRY_COMPARE_WITH_TIMEOUT(program->region("xx-two").loaded, loaded, long_time);
        available = both - loaded;
        QVERIFY(measure());
        QCOMPARE(missing("xx-one"), 100);
        manager.pause("xx-two");
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state("xx-two")), int(MapState::Paused), long_time);
        QCOMPARE(program->region("xx-two").loaded, loaded);
        QCOMPARE(missing("xx-one"), 100);
        available = both - loaded - 1;
        QVERIFY(measure());
        QCOMPARE(program->region("xx-two").loaded, loaded);
        QCOMPARE(missing("xx-one"), 101);
        available = needed;
        QVERIFY(measure());
        manager.cancel("xx-two");
        QTRY_VERIFY_WITH_TIMEOUT(!program->region("xx-two").is_wanted, long_time);
        QCOMPARE(missing("xx-one"), 0);
        available = 1'000'000'000;
        QVERIFY(manager.install("xx-one"));
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state()), int(MapState::Installed), long_time);
        QVERIFY(!program->region().can_install && !program->region().is_wanted);
        QCOMPARE(missing("xx-one"), 0);
    }

    void survivesAFullDisk() {
        m_server->publish(package("xx-one", first_build, "Old"));
        installNow();
        if (QTest::currentTestFailed()) return;
        Package next = package("xx-one", second_build, "New");
        next.folder.search += "more";
        next.pack();
        m_server->publish(next);
        std::atomic<bool> is_full = false;
        MapManagerOptions limited = options();
        limited.store.free_space = [&] { return is_full ? qint64(5000) : qint64(1'000'000'000); };
        /* somebody else fills it after the check */
        std::atomic<int> tries = 0;
        limited.store.before_write = [&] {
            if (tries++ == 0) is_full = true;
            return !is_full;
        };
        const std::unique_ptr<Program> program = start(limited);
        QVERIFY(program && program->manager->install("xx-one"));
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state()), int(MapState::Failed), long_time);
        QCOMPARE(int(program->failure()), int(MapFailure::NoSpace));
        QVERIFY(program->region().problem.missing > 0);
        QCOMPARE(names(), QStringList("Old"));
        /* what was loaded is still there */
        requested();
        is_full = false;
        program->manager->resume("xx-one");
        QTRY_COMPARE_WITH_TIMEOUT(program->region().installed_build, second_build, long_time);
        QCOMPARE(requested(), QList<QByteArray>());
    }

    /** Then not even the list can be written. What the user gives up has to give back its space nevertheless. */
    void freesSpaceOnAFullDisk() {
        for (const char *region : {"xx-one", "xx-two", "xx-three"})
            m_server->publish(package(region, first_build, region));
        std::atomic<bool> is_full = false, has_reserve = true;
        const QString last = m_maps + "/installed.json.last";
        MapManagerOptions limited = options();
        limited.store.free_space = [&] { return is_full ? qint64(0) : qint64(1'000'000'000); };
        limited.store.before_write = [&] { return !is_full; };
        limited.store.before_list = [&] { return !is_full || (has_reserve && !QFile::exists(last)); };
        std::unique_ptr<Program> program = start(limited);
        QVERIFY(program);
        MapManager &manager = *program->manager;
        QVERIFY(manager.install("xx-one") && manager.install("xx-three"));
        for (const char *region : {"xx-one", "xx-three"})
            QTRY_COMPARE_WITH_TIMEOUT(int(program->state(region)), int(MapState::Installed), long_time);

        /* the space of the last list is enough for the next one */
        is_full = true;
        QVERIFY(QFile::exists(last));
        QVERIFY(manager.remove("xx-three"));
        QTRY_VERIFY_WITH_TIMEOUT(!QDir().exists(m_maps + "/xx-three") && entry("xx-three").isEmpty(), long_time);
        QVERIFY(!manager.problem());
        is_full = false;
        has_reserve = false;

        /* now nothing at all can be written, it gets full while xx-two is loaded */
        const auto connection = connect(&manager, &MapManager::regionChanged, this, [&] {
            if (program->state("xx-two") == MapState::Installing) is_full = true;
        });
        QVERIFY(manager.install("xx-two"));
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state("xx-two")), int(MapState::Failed), long_time);
        disconnect(connection);
        QCOMPARE(int(program->failure("xx-two")), int(MapFailure::NoSpace));
        QTRY_COMPARE_WITH_TIMEOUT(int(manager.problem().failure), int(MapFailure::NoSpace), long_time);
        QVERIFY(!all("xx-two").isEmpty());
        manager.cancel("xx-two");
        QTRY_VERIFY_WITH_TIMEOUT(!QDir().exists(m_maps + "/xx-two/2026110101-car.part"), long_time);
        QVERIFY(entry("xx-two").wanted);

        /* a map isn't deleted as long as the list on the disk says that it is used */
        manager.remove("xx-one");
        QTest::qWait(200);
        QCOMPARE(all("xx-one"), installedFiles("2026110101-car"));
        QCOMPARE(names(), QStringList("xx-one"));

        is_full = false;
        manager.setMapsInUse(program->used());
        QTRY_VERIFY_WITH_TIMEOUT(!QDir().exists(m_maps + "/xx-one"), long_time);
        QTRY_VERIFY_WITH_TIMEOUT(entry("xx-one").isEmpty() && entry("xx-two").isEmpty(), long_time);
        QTRY_VERIFY_WITH_TIMEOUT(!manager.problem(), long_time);
        program.reset();
        QCOMPARE(names(), QStringList());
    }

    /** One failure isn't for ever */
    void forgetsAProblemThatIsGone() {
        for (const char *region : {"xx-one", "xx-two"}) m_server->publish(package(region, first_build, region));
        std::atomic<bool> is_broken = false;
        MapManagerOptions limited = options();
        limited.store.before_list = [&] { return !is_broken; };
        const std::unique_ptr<Program> program = start(limited);
        QVERIFY(program);
        MapManager &manager = *program->manager;
        QVERIFY(manager.install("xx-one"));
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state("xx-one")), int(MapState::Installed), long_time);
        is_broken = true;
        QVERIFY(manager.install("xx-two"));
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state("xx-two")), int(MapState::Failed), long_time);
        QTRY_COMPARE_WITH_TIMEOUT(int(manager.problem().failure), int(MapFailure::WriteError), long_time);
        is_broken = false;
        bool is_told = false;
        connect(&manager, &MapManager::regionsChanged, this, [&] { is_told |= !manager.problem(); });
        manager.resume("xx-two");
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state("xx-two")), int(MapState::Installed), long_time);
        QTRY_VERIFY_WITH_TIMEOUT(is_told, long_time);
        QVERIFY(!manager.problem());
    }

    /** What an interrupted step has left is made again, so it isn't used space */
    void leftoversDontNeedSpace() {
        Package map = package("xx-one", first_build);
        map.folder.search += QByteArray(5'000'000, 's');
        map.pack();
        m_server->publish(map);
        const QString part = m_maps + "/xx-one/2026110101-car.part/";
        QStringList at_download;
        MapManagerOptions limited = options();
        limited.store.free_space = [&] { return 6'500'000 - usedSpace(); };
        limited.store.at_step = [&](const char *step) {
            if (step == QByteArray("load the files"))
                at_download = QDir(part).entryList({"*.unpacking", "search.sqlite.download"}, QDir::Files);
        };
        const auto stopBeforeUnpacking = [&] {
            MapManagerOptions broken = limited;
            broken.store.before_write = [] { return false; };
            const std::unique_ptr<Program> program = start(broken);
            QVERIFY(program && program->manager->install("xx-one"));
            QTRY_COMPARE_WITH_TIMEOUT(int(program->state()), int(MapState::Failed), long_time);
        };
        for (const bool is_unpacked : {false, true}) {
            stopBeforeUnpacking();
            if (QTest::currentTestFailed()) return;
            QVERIFY(QFile::exists(part + "search.sqlite.download"));
            if (is_unpacked)
                QVERIFY(VectorMap::Archive::writeFile(part + "search.sqlite", map.folder.search));
            else
                QVERIFY(VectorMap::Archive::writeFile(part + "search.sqlite.unpacking", QByteArray(3'000'000, 's')));
            const std::unique_ptr<Program> program = start(limited);
            QVERIFY(program);
            program->manager->resume("xx-one");
            QTRY_VERIFY2_WITH_TIMEOUT(
                program->state() == MapState::Installed || program->state() == MapState::Failed, "", long_time);
            QVERIFY2(program->state() == MapState::Installed, qPrintable(program->region().problem.text()));
            QCOMPARE(at_download, is_unpacked ? QStringList() : QStringList("search.sqlite.download"));
            QTRY_COMPARE_WITH_TIMEOUT(all("xx-one"), installedFiles("2026110101-car"), long_time);
            QVERIFY(program->manager->remove("xx-one"));
            QTRY_VERIFY_WITH_TIMEOUT(!QDir().exists(m_maps + "/xx-one"), long_time);
        }
    }

    void refusesFilesThatAreTooLarge() {
        m_server->publish(package("xx-one", first_build));
        MapManagerOptions limited = options();
        limited.store.largest_file = 1000;
        const std::unique_ptr<Program> program = start(limited);
        QVERIFY(program && program->manager->install("xx-one"));
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state()), int(MapState::Failed), long_time);
        QCOMPARE(int(program->failure()), int(MapFailure::TooLargeForDisk));
    }

    /** The place of a card that was removed is nothing, or an empty folder on another disk */
    void survivesARemovedStorage() {
        const QString card = m_dir->filePath("card"), other = m_dir->filePath("other");
        QVERIFY(QDir().mkpath(card) && QDir().mkpath(other));
        QVERIFY(makeLink(card, m_maps));
        m_server->publish(package("xx-one", first_build));
        m_server->publish(package("xx-two", first_build));
        installNow();
        if (QTest::currentTestFailed()) return;
        const std::unique_ptr<Program> program = start();
        QVERIFY(program);
        for (const bool is_empty : {false, true}) {
            removeLink(m_maps);
            if (is_empty) QVERIFY(makeLink(other, m_maps));
            QVERIFY(program->manager->install("xx-two"));
            QTRY_COMPARE_WITH_TIMEOUT(int(program->state("xx-two")), int(MapState::Failed), long_time);
            QCOMPARE(int(program->failure("xx-two")), int(MapFailure::NoStorage));
            QTRY_COMPARE_WITH_TIMEOUT(int(program->manager->problem().failure), int(MapFailure::NoStorage), long_time);
            /* what is there isn't changed by the last tries to save something either */
            QTest::qWait(100);
            QCOMPARE(QFileInfo::exists(m_maps), is_empty);
            QCOMPARE(QDir(other).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot), QStringList());
            if (is_empty) removeLink(m_maps);
            QVERIFY(makeLink(card, m_maps));
        }
        program->manager->resume("xx-two");
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state("xx-two")), int(MapState::Installed), long_time);
        QCOMPARE(int(program->state("xx-one")), int(MapState::Installed));
        QVERIFY(!program->manager->problem());
        removeLink(m_maps);
    }

    void isNotCreatedOnAnotherDisk() {
        m_server->publish(package("xx-one", first_build));
        MapManagerOptions elsewhere = options();
        elsewhere.store.may_create_folder = false;
        const std::unique_ptr<Program> program = start(elsewhere);
        QVERIFY(program && program->manager->install("xx-one"));
        QTRY_COMPARE_WITH_TIMEOUT(int(program->failure()), int(MapFailure::NoStorage), long_time);
        QVERIFY(!QDir().exists(m_maps));
        QVERIFY(QDir().mkpath(m_maps));
        program->manager->resume("xx-one");
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state()), int(MapState::Installed), long_time);
    }

    void onlyOneProgramChangesTheMaps() {
        m_server->publish(package("xx-one", first_build));
        m_server->publish(package("xx-two", first_build));
        installNow();
        if (QTest::currentTestFailed()) return;
        std::unique_ptr<Program> first = start();
        const std::unique_ptr<Program> second = start();
        QVERIFY(first && second);
        QCOMPARE(int(second->manager->problem().failure), int(MapFailure::InUse));
        /* it can still use them, and see what is there */
        QCOMPARE(second->maps.all().size(), 1u);
        QCOMPARE(int(second->state("xx-one")), int(MapState::Installed));
        QVERIFY(second->manager->install("xx-two"));
        QTRY_COMPARE_WITH_TIMEOUT(int(second->state("xx-two")), int(MapState::Failed), long_time);
        QCOMPARE(int(second->failure("xx-two")), int(MapFailure::InUse));
        QVERIFY(second->manager->remove("xx-one"));
        QTest::qWait(50);
        /* it is still a good map */
        QCOMPARE(int(second->manager->problem().failure), int(MapFailure::InUse));
        QCOMPARE(int(second->state("xx-one")), int(MapState::Installed));
        QCOMPARE(int(second->failure("xx-one")), int(MapFailure::None));
        QCOMPARE(entry("xx-one").active, "2026110101-car");
        first.reset();
        second->manager->resume("xx-two");
        QTRY_COMPARE_WITH_TIMEOUT(int(second->state("xx-two")), int(MapState::Installed), long_time);
    }

    /** Like a virus scanner. On Windows nobody else can replace the file while it is open. */
    void waitsForAnotherReader() {
        m_server->publish(package("xx-one", first_build));
        m_server->publish(package("xx-two", first_build));
        installNow();
        if (QTest::currentTestFailed()) return;
        const std::unique_ptr<Program> program = start();
        QVERIFY(program);
        QFile file(m_maps + "/installed.json");
        QVERIFY(file.open(QIODevice::ReadOnly));
        QTimer::singleShot(700, &file, [&] { file.close(); });
        QVERIFY(program->manager->install("xx-two"));
        QTRY_VERIFY_WITH_TIMEOUT(program->state("xx-two") == MapState::Installed && !file.isOpen(), long_time);
        QCOMPARE(entry("xx-two").active, "2026110101-car");
    }

    void leavesALaterVersionAlone() {
        m_server->publish(package("xx-one", first_build));
        m_server->publish(package("xx-two", first_build));
        installNow();
        if (QTest::currentTestFailed()) return;
        const QByteArray later = read("installed.json").replace("\"version\": 1", "\"version\": 2");
        QVERIFY(VectorMap::Archive::writeFile(m_maps + "/installed.json", later));
        const std::unique_ptr<Program> program = start();
        QVERIFY(program);
        QCOMPARE(int(program->manager->problem().failure), int(MapFailure::NewerVersion));
        QCOMPARE(int(program->state()), int(MapState::Installed));
        QVERIFY(program->manager->install("xx-two"));
        QTRY_COMPARE_WITH_TIMEOUT(int(program->failure("xx-two")), int(MapFailure::NewerVersion), long_time);
        QCOMPARE(read("installed.json"), later);
    }

    void findsAndRepairsDamage() {
        m_server->publish(package("xx-one", first_build));
        installNow();
        if (QTest::currentTestFailed()) return;
        requested();
        const QString file = m_maps + "/xx-one/2026110101-car/routing.tar";
        QByteArray data = read("xx-one/2026110101-car/routing.tar");
        data[data.size() / 2] = static_cast<char>(data[data.size() / 2] ^ 1);
        QVERIFY(VectorMap::Archive::writeFile(file, data));
        {
            const std::unique_ptr<Program> program = start();
            QVERIFY(program);
            /* the start doesn't look for that */
            QCOMPARE(int(program->state()), int(MapState::Installed));
            QSignalSpy checked(program->manager.get(), &MapManager::checked);
            program->manager->checkMaps();
            QTRY_COMPARE_WITH_TIMEOUT(checked.size(), 1, long_time);
            QCOMPARE(program->region().damaged, QStringList("routing.tar"));
            QVERIFY(program->manager->install("xx-one"));
            QTRY_VERIFY_WITH_TIMEOUT(
                program->region().damaged.isEmpty() && program->state() == MapState::Installed, long_time);
            QCOMPARE(requested(), (QList<QByteArray>{"manifest.json", "routing-car.tar.zst"}));
            QCOMPARE(entry().active, "2026110101-car-r2");
            program->manager->checkMaps();
            QTRY_COMPARE_WITH_TIMEOUT(checked.size(), 2, long_time);
            QVERIFY(program->region().damaged.isEmpty());
            program->manager->checkMaps();
            program->manager->stopChecking();
            QVERIFY(!program->manager->isChecking());
        }
        startAndClean();
        QCOMPARE(all("xx-one"), installedFiles("2026110101-car-r2"));
    }

    /** The user needs this most when the card has a problem */
    void repairsAMapThatCantBeOpened_data() {
        QTest::addColumn<bool>("has_old");
        QTest::addColumn<bool>("is_missing");
        QTest::newRow("a damaged file") << false << false;
        QTest::newRow("a missing folder") << false << true;
        QTest::newRow("a damaged file after an update") << true << false;
        QTest::newRow("a missing folder after an update") << true << true;
    }
    void repairsAMapThatCantBeOpened() {
        QFETCH(const bool, has_old);
        QFETCH(const bool, is_missing);
        if (has_old) {
            m_server->publish(package("xx-one", first_build, "Old"));
            installNow();
            if (QTest::currentTestFailed()) return;
        }
        m_server->publish(package("xx-one", second_build, "New"));
        installNow();
        if (QTest::currentTestFailed()) return;
        const QString build = m_maps + "/xx-one/2026120101-car";
        if (!is_missing)
            QVERIFY(QFile::resize(build + "/tiles.pmtiles", 10));
        else
            deleteFolder(has_old ? build : m_maps + "/xx-one");
        const QStringList before = has_old ? QStringList("Old") : QStringList();
        QCOMPARE(names(), before);
        {
            const std::unique_ptr<Program> program = start();
            QVERIFY(program);
            MapRegion region = program->region();
            QVERIFY(region.is_broken);
            QCOMPARE(int(region.state), int(has_old ? MapState::UpdateAvailable : MapState::Failed));
            QCOMPARE(region.installed_build, has_old ? first_build : 0);
            QCOMPARE(int(region.problem.failure), int(has_old ? MapFailure::None : MapFailure::NotUsable));
            QCOMPARE(region.names["en"], "New");
            /* the one that still works isn't deleted because of that */
            QTest::qWait(50);
            QCOMPARE(names(), before);
            has_old ? void(program->manager->install("xx-one")) : program->manager->resume("xx-one");
            QTRY_VERIFY2_WITH_TIMEOUT(
                program->region().installed_build == second_build && program->state() == MapState::Installed,
                qPrintable(program->region().problem.text()), long_time);
            region = program->region();
            QVERIFY(!region.is_broken && !region.problem);
            QVERIFY(!program->manager->install("xx-one"));
            QCOMPARE(names(), QStringList("New"));
        }
        startAndClean();
        QCOMPARE(all("xx-one"), installedFiles("2026120101-car-r2"));
        QCOMPARE(names(), QStringList("New"));
    }

    /** The map can still be opened, but not everything of it can be used. That is known without checking all files. */
    void noticesAFileThatIsTooShort() {
        m_server->publish(package("xx-one", first_build));
        installNow();
        if (QTest::currentTestFailed()) return;
        QVERIFY(QFile::resize(m_maps + "/xx-one/2026110101-car/search.sqlite", 10));
        const std::unique_ptr<Program> program = start();
        QVERIFY(program);
        QCOMPARE(int(program->state()), int(MapState::Installed));
        QCOMPARE(program->region().damaged, QStringList("search.sqlite"));
        requested();
        QVERIFY(program->manager->install("xx-one"));
        QTRY_VERIFY_WITH_TIMEOUT(
            program->region().damaged.isEmpty() && program->state() == MapState::Installed, long_time);
        QCOMPARE(requested(), (QList<QByteArray>{"manifest.json", "search.sqlite.zst"}));
        QCOMPARE(entry().active, "2026110101-car-r2");
        QVERIFY(!program->manager->install("xx-one"));
    }

    /** Without a list from the server the user can still see that a map is broken, and remove what is left */
    void removesAMapThatCantBeOpened() {
        m_server->publish(package("xx-one", first_build));
        installNow();
        if (QTest::currentTestFailed()) return;
        QVERIFY(QFile::resize(m_maps + "/xx-one/2026110101-car/tiles.pmtiles", 10));
        const Program program(m_maps, options_for({}));
        QTRY_VERIFY_WITH_TIMEOUT(program.manager->isLoaded(), long_time);
        QCOMPARE(program.manager->regions().size(), 1u);
        QCOMPARE(int(program.state()), int(MapState::Failed));
        QVERIFY(program.region().problem.text().contains("wrong size"));
        QVERIFY(!program.region().names["en"].isEmpty());
        QVERIFY(program.manager->remove("xx-one"));
        QTRY_VERIFY_WITH_TIMEOUT(!QDir().exists(m_maps + "/xx-one"), long_time);
        QCOMPARE(program.manager->regions().size(), 0u);
    }

    /** What the interface does when something changes */
    void checkCanBeUsedByItsSignals() {
        for (const char *region : {"xx-one", "xx-two"}) m_server->publish(package(region, first_build, region));
        installNow("xx-one");
        if (!QTest::currentTestFailed()) installNow("xx-two");
        if (QTest::currentTestFailed()) return;
        const std::unique_ptr<Program> program = start();
        QVERIFY(program);
        MapManager &manager = *program->manager;
        QSignalSpy checked(&manager, &MapManager::checked);
        int changes = 0;
        const auto asking = connect(&manager, &MapManager::regionChanged, this, [&](const QString &id) {
            changes++;
            manager.region(id);
            QCOMPARE(manager.regions().size(), 2u);
        });
        manager.checkMaps();
        QTRY_COMPARE_WITH_TIMEOUT(checked.size(), 1, long_time);
        QVERIFY(changes >= 4);
        QVERIFY(!program->region("xx-one").is_checking && !program->region("xx-two").is_checking);

        /* at the beginning of a map, and at its end */
        for (const bool at_end : {false, true}) {
            const auto stopping = connect(&manager, &MapManager::regionChanged, this, [&](const QString &id) {
                if (id == "xx-one" && program->region("xx-one").is_checking != at_end) manager.stopChecking();
            });
            const qsizetype before = checked.size();
            manager.checkMaps();
            QTRY_COMPARE_WITH_TIMEOUT(checked.size(), before + 1, long_time);
            QTest::qWait(50);
            QVERIFY(!manager.isChecking());
            QCOMPARE(checked.size(), before + 1);
            disconnect(stopping);
        }
        disconnect(asking);

        bool is_removed = false;
        const auto removing = connect(&manager, &MapManager::regionChanged, this, [&](const QString &id) {
            if (id != "xx-one" || !program->region("xx-one").is_checking || std::exchange(is_removed, true)) return;
            manager.remove("xx-one");
        });
        const qsizetype before = checked.size();
        manager.checkMaps();
        QTRY_COMPARE_WITH_TIMEOUT(checked.size(), before + 1, long_time);
        disconnect(removing);
        QCOMPARE(int(program->state("xx-one")), int(MapState::Available));
        QCOMPARE(int(program->state("xx-two")), int(MapState::Installed));
    }

    /** They are only needed to load a package, so a good map of the user can be without them */
    void checksOnlyWhatHasAHash() {
        PackageFolder folder;
        QVERIFY(folder.write(m_maps + "/xx-one/2026110101-car"));
        const auto damaged = [&] {
            const Program program(m_maps, options_for({}));
            QSignalSpy checked(program.manager.get(), &MapManager::checked);
            if (!QTest::qWaitFor([&] { return program.manager->isLoaded(); }, long_time)) return QStringList("no map");
            program.manager->checkMaps();
            if (!QTest::qWaitFor([&] { return !checked.isEmpty(); }, long_time)) return QStringList("no end");
            return program.region().damaged;
        };
        QCOMPARE(damaged(), QStringList());
        /* the ones that are there are used */
        folder.set("parts.1.installed.sha256", QString(64, 'a'));
        folder.set("parts.2.installed.sha256", QString::fromLatin1(sha256(folder.routing)));
        QVERIFY(folder.write(m_maps + "/xx-one/2026110101-car"));
        QCOMPARE(damaged(), QStringList("search.sqlite"));
    }

    /** The file was lost, but the maps are still there */
    void survivesALostList() {
        m_server->publish(package("xx-one", first_build, "Old"));
        installNow();
        m_server->publish(package("xx-one", second_build, "New"));
        if (!QTest::currentTestFailed()) installNow();
        if (QTest::currentTestFailed()) return;
        QVERIFY(QFile::remove(m_maps + "/installed.json"));
        QCOMPARE(names(), QStringList("New"));
        startAndClean();
        QCOMPARE(names(), QStringList("New"));
        QVERIFY(QFile::remove(m_maps + "/installed.json"));
        QFile::remove(m_maps + "/installed.json.last");
        QCOMPARE(names(), QStringList("New"));
        const std::unique_ptr<Program> program = start();
        QVERIFY(program);
        QCOMPARE(int(program->state()), int(MapState::Installed));
        QVERIFY(program->region().is_by_hand);
    }

#pragma endregion

    void everyFailureHasAText() {
        for (int i = int(MapFailure::Download); i <= int(MapFailure::Unknown); i++) {
            const auto failure = static_cast<MapFailure>(i);
            const QString text = MapProblem(failure).text();
            QVERIFY2(text.endsWith('.'), qPrintable(QString::number(i) + ' ' + text));
            if (failure != MapFailure::Unknown) QCOMPARE(int(MapProblem::fromName(MapProblem::nameOf(failure))), i);
        }
        QCOMPARE(MapProblem().text(), QString());
        QCOMPARE(int(MapProblem::fromName("of a later version")), int(MapFailure::Unknown));
    }

#if defined(NAVIT_ENABLE_PACKAGE_SEARCH) && !defined(NAVIT_TEST_STATIC_PLUGINS)
    /**
     * All files have the right hashes, but they can't be used. The last map has to stay then.
     *
     * **This has to be the last test:** the plugins stay, and the others have no real index.
     */
    void refusesPartsThatCantBeUsed() {
        PackageFolder folder("xx-one", "Old", first_build);
        const QString file = m_dir->filePath("index.sqlite");
        SearchFile::write(file);
        QFile index(file);
        QVERIFY(index.open(QIODevice::ReadOnly));
        folder.search = index.readAll();
        QVERIFY(folder.search.size() > 5 * 4096);
        QVERIFY(PluginRegistry::instance().add("map_package"));
        const bool has_routes = PluginRegistry::instance().add("routing_valhalla");
        m_server->publish(Package(folder));
        installNow();
        if (QTest::currentTestFailed()) return;

        const std::unique_ptr<Program> program = start();
        QVERIFY(program);
        qint64 build = second_build;
        const auto isRefused = [&](PackageFolder next) {
            next.set("build", build++);
            m_server->publish(Package(next));
            if (!load(*program->manager) || !program->manager->install("xx-one")) return QString("not offered");
            const bool has_ended = QTest::qWaitFor(
                [&] { return program->state() == MapState::Failed || program->state() == MapState::Installed; },
                long_time);
            if (!has_ended || program->failure() != MapFailure::Damaged) return QString("not refused");
            if (program->region().installed_build != first_build) return QString("the old one is gone");
            return program->region().problem.detail;
        };
        /* a page in the middle, which nobody reads when it is opened */
        PackageFolder next = folder;
        next.search.replace(4 * 4096, 4096, QByteArray(4096, '\xff'));
        QCOMPARE(isRefused(next), "search");
        next = folder;
        next.search = QByteArray("SQLite format 3\0", 16) + QByteArray(100, 's');
        QCOMPARE(isRefused(next), "search");
        if (has_routes) {
            next = folder;
            next.routing.replace(1024, next.routing.size() - 1024, QByteArray(next.routing.size() - 1024, '\xff'));
            const QString problem = isRefused(next);
            QVERIFY2(problem.contains("routes: "), qPrintable(problem));
        }
        QCOMPARE(names(), QStringList("Old"));

        folder.set("build", build);
        folder.set("name.en", "New");
        m_server->publish(Package(folder));
        QVERIFY(load(*program->manager) && program->manager->install("xx-one"));
        QTRY_COMPARE_WITH_TIMEOUT(program->region().installed_build, build, long_time);
    }
#endif
};

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    const QStringList arguments = QCoreApplication::arguments();
    if (arguments.value(1) == "--until-killed" && arguments.size() == 5) return run_until_killed(arguments);
    TestMapManager test;
    return run_test_part(test);
}

#include "testMapManager.moc"
