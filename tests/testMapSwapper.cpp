#include <QDir>
#include <QFile>
#include <QProcess>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <cstdio>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>

#include "NavitRoutingPlugin.h"
#include "core/map_swapper.h"
#include "core/read_failures.h"
#include "core/region_package.h"
#include "map_fixture.h"
#include "package_folder.h"
#include "sanitizers.h"
#include "unreadable_file.h"

using namespace std::chrono_literals;

/** For what waits for a disk, others may keep it busy */
static constexpr int long_time = 60000 * slower;

/** @brief When other maps are opened, and what happens if a disk disappears. testMapSwap.cpp has the whole program. */
class TestMapSwapper : public QObject {
    Q_OBJECT

    /** What the core does in Navit: another thread uses the maps a bit later */
    struct Program {
        std::mutex mutex;
        MapCollection maps;
        MapSwapState obstacle = MapSwapState::Done;
        int uses = 0;
        std::vector<std::jthread> threads;
        std::unique_ptr<MapSwapper> swapper;
        QStringList notices;
        QList<QStringList> told;
        int storage_changes = 0;

        Program(const MapSources &sources, const MapSwapper::Times &times) : maps(sources.open()) {
            swapper = std::make_unique<MapSwapper>(
                sources,
                MapSwapper::Program{
                    .maps = [this] { return current(); },
                    .use =
                        [this](const MapCollection &next, std::function<void()> done) {
                            uses++;
                            threads.emplace_back([this, next, done = std::move(done)] {
                                std::this_thread::sleep_for(5ms);
                                set(next);
                                done();
                            });
                        },
                    .obstacle = [this] { return obstacle; }},
                times);
            connect(swapper.get(), &MapSwapper::noticed, [this](const QString &text) { notices << text; });
            connect(swapper.get(), &MapSwapper::storageChanged, [this] { storage_changes++; });
            connect(swapper.get(), &MapSwapper::packagesChanged, [this](const QStringList &all) { told << all; });
        }
        /** Like the core thread, which is finished before the swapper is destroyed */
        ~Program() { threads.clear(); }

        MapCollection current() {
            const std::lock_guard lock(mutex);
            return maps;
        }
        void set(MapCollection next) {
            const std::lock_guard lock(mutex);
            std::swap(maps, next);
        }
        QStringList names() {
            QStringList ret;
            const MapCollection now = current();
            for (const Map &map : now.all()) ret << (map.package() ? map.package()->region : map.options().path);
            return ret;
        }
        bool isDone() const { return swapper->state() == MapSwapState::Done; }
    };

    static MapSwapper::Times fast() {
        return {.settle = 30ms, .interval = 10ms, .longest = 1h, .look = 20ms, .try_again = 1h};
    }

    std::unique_ptr<QTemporaryDir> m_dir;
    QString m_maps;

    bool write(const char *region, qint64 build = 2026110101, const QString &root = {}) const {
        const QString folder = QString("%1/%2/%3-car").arg(root.isEmpty() ? m_maps : root, region).arg(build);
        return PackageFolder(region, region, build).write(folder);
    }
    bool remove(const char *region) const { return QDir(m_maps + '/' + region).removeRecursively(); }

    /** A place where a disk can be mounted. A junction on Windows, everybody can make these. */
    static bool mount(const QString &disk, const QString &place) {
#ifdef Q_OS_WIN
        QProcess process;
        process.start("cmd", {"/c", "mklink", "/J", QDir::toNativeSeparators(place), QDir::toNativeSeparators(disk)});
        return process.waitForFinished(long_time) && process.exitCode() == 0;
#else
        return QFile::link(disk, place);
#endif
    }
    /** The files that are open stay open */
    static bool unmount(const QString &place) {
#ifdef Q_OS_WIN
        return QDir().rmdir(place);
#else
        return QFile::remove(place);
#endif
    }

   private slots:
    void initTestCase() { QVERIFY(MapFixture::init()); }

    void init() {
        m_dir = std::make_unique<QTemporaryDir>();
        QVERIFY(m_dir->isValid());
        m_maps = m_dir->filePath("maps");
        ReadFailures::take();
    }

    /** Several changes are one, and what is open stays open */
    void opensOnlyWhatIsNew() {
        QVERIFY(write("xx-one"));
        Program program({.folder = m_maps}, fast());
        const Map first = program.current().all()[0];
        QVERIFY(program.isDone());
        QSignalSpy states(program.swapper.get(), &MapSwapper::stateChanged);
        QVERIFY(write("xx-two"));
        program.swapper->request();
        QCOMPARE(int(program.swapper->state()), int(MapSwapState::Settling));
        QVERIFY(write("xx-three"));
        program.swapper->request();
        QTRY_VERIFY_WITH_TIMEOUT(program.isDone(), long_time);
        QCOMPARE(program.names(), QStringList({"xx-one", "xx-three", "xx-two"}));
        QCOMPARE(program.uses, 1);
        QVERIFY(program.current().all()[0] == first);
        QCOMPARE(states.size(), 3);
        QCOMPARE(program.swapper->packagesInUse().size(), 3);

        /* nothing is different, so nobody has to do anything */
        program.swapper->request();
        QTRY_VERIFY_WITH_TIMEOUT(program.isDone(), long_time);
        QCOMPARE(program.uses, 1);

        /* a request that comes while the maps are opened isn't lost. That can be over before somebody looks at the
         * state, so this needs the signal. */
        QVERIFY(write("xx-four"));
        int openings = 0;
        bool is_written = false;
        const QObject context; /* is gone before what the function uses */
        connect(program.swapper.get(), &MapSwapper::stateChanged, &context, [&] {
            if (program.swapper->state() != MapSwapState::Opening || openings++) return;
            is_written = write("xx-five");
            program.swapper->request();
        });
        program.swapper->request();
        QTRY_VERIFY_WITH_TIMEOUT(openings > 0 && program.isDone(), long_time);
        QVERIFY(is_written);
        QCOMPARE(openings, 2);
        QCOMPARE(program.names().size(), 5);
        QVERIFY(program.notices.isEmpty());
        QCOMPARE(program.storage_changes, 0);
    }

    void waitsForAGoodMoment() {
        QVERIFY(QDir().mkpath(m_maps));
        MapSwapper::Times times = fast();
        times.longest = 400ms;
        Program program({.folder = m_maps}, times);
        QVERIFY(write("xx-one"));
        program.obstacle = MapSwapState::Maneuver;
        program.swapper->request();
        QTRY_COMPARE_WITH_TIMEOUT(int(program.swapper->state()), int(MapSwapState::Maneuver), long_time);
        program.obstacle = MapSwapState::Calculation;
        QTRY_VERIFY_WITH_TIMEOUT(program.swapper->state() != MapSwapState::Maneuver, long_time);
        program.obstacle = MapSwapState::Done;
        QTRY_COMPARE_WITH_TIMEOUT(program.names(), QStringList("xx-one"), long_time);
        QTRY_VERIFY_WITH_TIMEOUT(program.isDone(), long_time);

        /* there may be no good moment for a long time */
        program.obstacle = MapSwapState::Maneuver;
        QVERIFY(write("xx-two"));
        QElapsedTimer waited;
        waited.start();
        program.swapper->request();
        QTRY_COMPARE_WITH_TIMEOUT(program.names().size(), 2, long_time);
        QCOMPARE_GE(waited.elapsed(), 390);
    }

    /** The files of the last build can be deleted as soon as nobody has them any more, and not before */
    void tellsWhichPackagesAreOpen() {
        QVERIFY(write("xx-one"));
        Program program({.folder = m_maps}, fast());
        const QString old_build = m_maps + "/xx-one/2026110101-car", new_build = m_maps + "/xx-one/2026120101-car";
        QCOMPARE(program.swapper->packagesInUse(), QStringList(old_build));
        std::optional<Map> route = program.current().all()[0]; /* it is followed until there is another one */
        route->setActive(false, MapUse::Search);
        QVERIFY(write("xx-one", 2026120101));
        program.swapper->request();
        QTRY_VERIFY_WITH_TIMEOUT(program.isDone(), long_time);
        QCOMPARE(program.current().all()[0].options().path, new_build);
        QCOMPARE(program.swapper->packagesInUse(), QStringList({new_build, old_build}));
        QTest::qWait(100);
        QCOMPARE(program.swapper->packagesInUse().size(), 2);
        route.reset();
        QTRY_COMPARE_WITH_TIMEOUT(program.swapper->packagesInUse(), QStringList(new_build), long_time);
        QVERIFY(QDir(old_build).removeRecursively());
        QCOMPARE(program.told.size(), 2);
        QTest::qWait(100);
        QVERIFY(program.notices.isEmpty());
    }

    /** Also if there is nothing left, and the driver is told it once */
    void goesOnWithoutADisk() {
        const QString disk = m_dir->filePath("disk"), card = m_dir->filePath("card");
        QVERIFY(write("xx-one") && write("xx-two", 2026110101, disk) && write("xx-three", 2026110101, disk));
        QVERIFY(mount(disk, card));
        Program program({.maps = {{.type = "package", .path = card}, {.type = "package", .path = m_maps}}}, fast());
        QCOMPARE(program.names(), QStringList({"xx-three", "xx-two", "xx-one"}));
        const Map stays = program.current().all()[2];
        {
            const MapCollection maps = program.current();
            Map(maps.all()[0]).setActive(false);
        }
        program.obstacle = MapSwapState::Maneuver; /* it doesn't matter, the map can't be read */
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("Going on without the map .*three"));
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("Going on without the map .*two"));
        QVERIFY(unmount(card));
        QTRY_COMPARE_WITH_TIMEOUT(program.names(), QStringList("xx-one"), long_time);
        QTRY_VERIFY_WITH_TIMEOUT(program.isDone(), long_time);
        QVERIFY(program.current().all()[0] == stays);
        QCOMPARE(program.notices, QStringList("These maps aren't there any more: xx-three, xx-two"));
        const QStringList problems = program.current().problems();
        for (const char *name : {"xx-two", "xx-three"})
            QVERIFY(problems.contains(QString("The map '%1' isn't there any more.").arg(name)));
        QCOMPARE(program.storage_changes, 1);
        QCOMPARE(program.uses, 1);
        /* it isn't told again and again */
        QTest::qWait(200);
        QCOMPARE(program.notices.size(), 1);
        QCOMPARE(program.uses, 1);

        /* and then it is there again */
        program.obstacle = MapSwapState::Done;
        QVERIFY(mount(disk, card));
        QTRY_COMPARE_WITH_TIMEOUT(program.names().size(), 3, long_time);
        QTRY_VERIFY_WITH_TIMEOUT(program.isDone(), long_time);
        QVERIFY(program.current().problems().isEmpty());
        QVERIFY(program.current().all()[2] == stays);
        QVERIFY(!program.current().all()[0].isEnabled()); /* the user has switched it off */
        QVERIFY(program.current().all()[1].isEnabled());
        /* once more if the disk came back while the files were looked at */
        QVERIFY(program.storage_changes == 2 || program.storage_changes == 3);
        QTest::qWait(200);
        QCOMPARE(program.uses, 2);

        /* a bad contact: the maps are left out again, but the driver knows it already */
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("Going on without the map .*three"));
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("Going on without the map .*two"));
        QVERIFY(unmount(card));
        QTRY_COMPARE_WITH_TIMEOUT(program.names(), QStringList("xx-one"), long_time);
        QCOMPARE(program.notices.size(), 1);
    }

    /** Somebody wants other maps at the same moment, and the files weren't looked at yet */
    void noticesItWithARequest() {
        const QString disk = m_dir->filePath("disk"), card = m_dir->filePath("card");
        QVERIFY(write("xx-one", 2026110101, disk) && mount(disk, card));
        MapSwapper::Times times = fast();
        times.look = 1h;
        Program program({.folder = card}, times);
        QVERIFY(unmount(card));
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("Going on without the map .*one"));
        program.swapper->request();
        QTRY_COMPARE_WITH_TIMEOUT(program.names(), QStringList(), long_time);
        QCOMPARE(program.notices, QStringList("The map 'xx-one' isn't there any more."));
        QCOMPARE(program.storage_changes, 1);
    }

    /** The disk is only there after the program was started */
    void findsADiskThatComesLater() {
        const QString disk = m_dir->filePath("disk"), card = m_dir->filePath("card");
        QVERIFY(write("xx-one", 2026110101, disk));
        QTest::ignoreMessage(QtCriticalMsg, QRegularExpression("Can't open the map .*card"));
        Program program({.maps = {{.type = "package", .path = card}}, .folder = m_maps}, fast());
        QCOMPARE(program.names(), QStringList());
        QTest::qWait(100);
        QCOMPARE(program.uses, 0);
        QVERIFY(mount(disk, card));
        QTRY_COMPARE_WITH_TIMEOUT(program.names(), QStringList("xx-one"), long_time);
        /* something can be installed on an empty disk, but it isn't what the swapper waits for */
        const int changes = program.storage_changes;
        QVERIFY(QDir().mkpath(m_maps));
        QTRY_COMPARE_WITH_TIMEOUT(program.storage_changes, changes + 1, long_time);
        QVERIFY(write("xx-two"));
        QTRY_COMPARE_WITH_TIMEOUT(program.names().size(), 2, long_time);
        QVERIFY(program.notices.isEmpty());
    }

    /** The place of a card is always there on many systems, with or without it */
    void findsACardInItsEmptyPlace_data() {
        QTest::addColumn<bool>("is_in_configuration");
        QTest::newRow("configuration") << true;
        QTest::newRow("installed maps") << false;
    }
    void findsACardInItsEmptyPlace() {
        QFETCH(bool, is_in_configuration);
        const QString disk = m_dir->filePath("disk"), card = m_dir->filePath("card");
        QVERIFY(write("xx-one", 2026110101, disk) && QDir().mkpath(card));
        MapSources sources{.folder = card};
        if (is_in_configuration) {
            QTest::ignoreMessage(QtCriticalMsg, QRegularExpression("Can't open the map .*card"));
            sources = {.maps = {{.type = "package", .path = card}}};
        }
        Program program(sources, fast());
        QSignalSpy states(program.swapper.get(), &MapSwapper::stateChanged);
        QTest::qWait(300);
        QCOMPARE(states.size(), 0);
        QCOMPARE(program.storage_changes, 0);
        /* the maps can have been copied by hand, so there isn't always a list of them */
        QVERIFY(QDir().rename(disk + "/xx-one", card + "/xx-one"));
        QTRY_COMPARE_WITH_TIMEOUT(program.names(), QStringList("xx-one"), long_time);
        QCOMPARE(program.storage_changes, 1);
        QVERIFY(program.notices.isEmpty());
    }

    /** The last map was removed, or the first one is still being loaded. That costs nothing until there is one. */
    void isQuietWithoutMaps() {
        QVERIFY(QDir().mkpath(m_maps));
        QVERIFY(VectorMap::Archive::writeFile(m_maps + "/installed.json", R"({"version":1,"regions":{}})"));
        const QString place = m_dir->filePath("place");
        QVERIFY(QDir().mkpath(place + "/xx-one/2026110101-car.part"));
        QTest::ignoreMessage(QtCriticalMsg, QRegularExpression("Can't open the map .*place"));
        Program program({.maps = {{.type = "package", .path = place}}, .folder = m_maps}, fast());
        QSignalSpy states(program.swapper.get(), &MapSwapper::stateChanged);
        QTest::qWait(500);
        QCOMPARE(program.storage_changes, 0);
        QCOMPARE(states.size(), 0);
        /* somebody who has installed one tells it */
        QVERIFY(write("xx-one"));
        QTest::ignoreMessage(QtCriticalMsg, QRegularExpression("Can't open the map .*place"));
        program.swapper->request();
        QTRY_COMPARE_WITH_TIMEOUT(program.names(), QStringList("xx-one"), long_time);
    }

    /** The files are there, but nobody can read them: the system doesn't know yet that the disk is gone */
    void noticesFilesThatCanNotBeRead() {
        const QString disk = m_dir->filePath("disk"), broken = m_dir->filePath("broken"),
                      card = m_dir->filePath("card");
        QVERIFY(write("xx-one", 2026110101, disk));
        const QString folder = "/xx-one/2026110101-car/";
        /* a folder can't be read like a file */
        for (const char *file : {"manifest.json", "tiles.pmtiles", "search.sqlite", "routing.tar"})
            QVERIFY(QDir().mkpath(broken + folder + file));
        QVERIFY(mount(disk, card));
        MapSwapper::Times times = fast();
        times.try_again = 50ms;
        Program program({.maps = {{.type = "package", .path = card}}}, times);
        const Map first = program.current().all()[0];
        const QString tiles = card + folder + "tiles.pmtiles";

        /* Another card, or the same one after a moment: the last file doesn't help any more, but a new one does */
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("Can't read .*tiles"));
        ReadFailures::report(tiles);
        QTRY_VERIFY_WITH_TIMEOUT(program.current().all()[0].id() != first.id(), long_time);
        QTRY_VERIFY_WITH_TIMEOUT(program.isDone(), long_time);
        QVERIFY(program.notices.isEmpty());
        QCOMPARE(program.storage_changes, 0);

        QVERIFY(unmount(card) && mount(broken, card));
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("Can't read .*tiles"));
        ReadFailures::report(tiles);
        QTest::ignoreMessage(QtCriticalMsg, QRegularExpression("Can't open the map .*card"));
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("Going on without the map"));
        QTRY_COMPARE_WITH_TIMEOUT(program.names(), QStringList(), long_time);
        QCOMPARE(program.notices, QStringList("The map 'xx-one' isn't there any more."));
        QTRY_VERIFY_WITH_TIMEOUT(program.isDone(), long_time);
        const int uses = program.uses;
        QTest::qWait(200);
        QCOMPARE(program.uses, uses);

        QVERIFY(unmount(card) && mount(disk, card));
        QTRY_COMPARE_WITH_TIMEOUT(program.names(), QStringList("xx-one"), long_time);
    }

    /** The routing data is in the memory, so nobody gets an error from the system. It is empty until it is opened
     * again. */
    void opensLostRoutingDataAgain() {
        if (!PluginRegistry::instance().add("routing_valhalla")) QSKIP("Navit is built without routing");
        QVERIFY(write("xx-one"));
        Program program({.folder = m_maps}, fast());
        const auto last = program.current().all()[0].routing();
        QVERIFY(last);
        const auto streets = [](const NavitRoutingData &data) {
            int ret = 0;
            const auto reader = data.streets()->read(std::nullopt);
            for (ItemReader::Step step; (step = reader->next()) != ItemReader::Step::End;)
                ret += step == ItemReader::Step::Item;
            return ret;
        };
        const int all = streets(*last);
        QCOMPARE_GT(all, 0);
        const QString path = program.current().all()[0].package()->routing->path;
        QVERIFY(QFile::copy(path, path + ".copy"));
        QVERIFY(makeUnreadable(path) > 0);
#ifndef Q_OS_WIN
        /* The open one is really empty there. This happens before it is noticed. */
        QCOMPARE(std::rename(QFile::encodeName(path + ".copy"), QFile::encodeName(path)), 0);
#endif
        QCOMPARE(streets(*last), 0);
        QTRY_VERIFY_WITH_TIMEOUT(program.current().all()[0].routing() != last, long_time);
        QCOMPARE(streets(*program.current().all()[0].routing()), all);
        QTRY_VERIFY_WITH_TIMEOUT(program.isDone(), long_time);
        QVERIFY(program.notices.isEmpty());
        /* the last one is still open and empty, but that doesn't matter */
        const int uses = program.uses;
        QTest::qWait(200);
        QCOMPARE(program.uses, uses);
    }

    /** One bad place in a file isn't a reason to open the map again and again */
    void livesWithABadPlace() {
        QVERIFY(write("xx-one"));
        Program program({.folder = m_maps}, fast());
        const QString tiles = program.current().all()[0].package()->tiles.path;
        for (int i = 0; i < 5; i++) {
            QTest::ignoreMessage(QtWarningMsg, QRegularExpression("Can't read .*tiles"));
            ReadFailures::report(tiles);
            QTRY_VERIFY_WITH_TIMEOUT(ReadFailures::take().isEmpty(), long_time);
            QTest::qWait(50);
            QTRY_VERIFY_WITH_TIMEOUT(program.isDone(), long_time);
        }
        QCOMPARE_LE(program.uses, 1);
        QCOMPARE(program.names(), QStringList("xx-one"));
    }

    /** Somebody has set other maps, for example a test. These aren't replaced only because a file is missing. */
    void leavesOtherMapsAlone() {
        QVERIFY(write("xx-one") && write("xx-two", 2026110101, m_dir->filePath("others")));
        Program program({.folder = m_maps}, fast());
        const MapCollection others = MapSources{.folder = m_dir->filePath("others")}.open();
        program.set(others);
        program.swapper->mapsChanged();
        /* the thread of the swapper may still look at the files of the last ones */
        QTRY_COMPARE_WITH_TIMEOUT(
            program.swapper->packagesInUse(), QStringList(others.all()[0].options().path), long_time);
        ReadFailures::report(others.all()[0].package()->tiles.path);
        QTest::qWait(100);
        QCOMPARE(program.uses, 0);
        QCOMPARE(program.names(), QStringList("xx-two"));
    }

    void endsAtAnyTime() {
        QVERIFY(write("xx-one"));
        for (int i = 0; i < 30; i++) {
            MapSwapper::Times times = fast();
            times.settle = times.interval = 1ms;
            times.look = 2ms;
            Program program({.folder = m_maps}, times);
            QVERIFY(write("xx-one", 2026110200 + i));
            program.swapper->request();
            QTest::qWait(i % 12);
        }
    }
};

QTEST_GUILESS_MAIN(TestMapSwapper)
#include "testMapSwapper.moc"
