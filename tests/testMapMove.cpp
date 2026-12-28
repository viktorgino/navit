/**
 * @file
 * @brief All maps get another place, like a card in the car, and that card can be pulled out at any moment
 *
 * The drives are invented: folders that play them, and a link that is the place where a card is.
 */

#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <thread>
#include <vector>

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QProcess>
#include <QScopeGuard>
#include <QSemaphore>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <csignal>
#include <unistd.h>
#endif

#include "core/installed_maps.h"
#include "core/map_settings.h"
#include "map_fixture.h"
#include "map_program.h"
#include "published_package.h"
#include "test_parts.h"

#ifdef NAVIT_TEST_STATIC_PLUGINS
#include <QtPlugin>
/* only these, see CMakeLists.txt */
Q_IMPORT_PLUGIN(BinfileMapPlugin)
Q_IMPORT_PLUGIN(TextfileMapPlugin)
Q_IMPORT_PLUGIN(PmtilesMapPlugin)
#endif

using namespace Publishing;

static constexpr qint64 card_size = 64'000'000'000;

/** @brief The folders of a test. The program has its maps inside of the device or on a card. */
struct Places {
    QString root;
    QString inner = root + "/device/maps", card = root + "/card", settings = root + "/settings.json";
    QString on_card = card + "/navit-maps";

    MapManagerOptions options() const {
        MapManagerOptions ret = options_for(QUrl());
        ret.inner_folder = inner;
        ret.settings_file = settings;
        ret.drives = [card = card] {
            std::vector<StorageDrive> drives;
            if (QFileInfo(card).isDir())
                drives.push_back({.folder = card, .name = "CARD", .free = card_size, .size = card_size});
            return drives;
        };
        return ret;
    }
    /** Where the maps are, like the start of Navit finds it out */
    QString used() const {
        const QString chosen = MapSettings::read(settings).folder;
        return chosen.isEmpty() ? inner : chosen;
    }
    /** The same as Navit: a folder on a card is never made at the start */
    MapManagerOptions optionsNow() const {
        MapManagerOptions ret = options();
        ret.store.may_create_folder = used() == inner;
        return ret;
    }
};

#pragma region Another process

static std::atomic<int> steps_left = 0;

[[noreturn]] static void kill_yourself() {
#ifdef Q_OS_WIN
    TerminateProcess(GetCurrentProcess(), 99);
#else
    kill(getpid(), SIGKILL);
#endif
    std::abort();
}

static bool is_moved(const Places &places) {
    const MapSettings settings = MapSettings::read(places.settings);
    return settings.moving_to.isEmpty() && settings.moved_from.isEmpty();
}

/** Move the maps to the card or back, but end after some steps. It returns 0 if everything was done before that. */
static int run_until_killed(const QStringList &arguments) {
    const Places places{arguments[2]};
    const QString target = arguments[3] == "card" ? places.on_card : places.inner;
    steps_left = arguments[4].toInt();
    MapManagerOptions options = places.optionsNow();
    options.store.at_step = [](const char *step) {
        if (steps_left-- != 1) return;
        QFile out;
        if (out.open(stdout, QIODevice::WriteOnly)) out.write(step);
        out.close();
        kill_yourself();
    };
    if (!MapFixture::init()) return 2;
    LiveProgram program(places.used(), options);
    bool is_started = false;
    QTimer timer;
    QObject::connect(&timer, &QTimer::timeout, [&] {
        MapManager &manager = *program.manager;
        if (!manager.isLoaded() || !manager.hasLookedForFiles()) return;
        if (!is_started) {
            is_started = manager.moveTo(target);
            return;
        }
        if (!manager.move() && program.isReady() && is_moved(places) && places.used() == target)
            QCoreApplication::quit();
    });
    timer.start(20);
    QTimer::singleShot(long_time / 2, [&] {
        const MapManager &manager = *program.manager;
        qWarning() << "Not ready: started" << is_started << "moves" << manager.move().has_value()
                   << manager.moveProblem().text() << manager.folder() << program.used() << program.isReady();
        QCoreApplication::exit(3);
    });
    program.manager->lookForFiles(true);
    return QCoreApplication::exec();
}

#pragma endregion

class TestMapMove : public QObject {
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    Places m_places;

    static Package package(const char *region = "xx-one", qint64 build = first_build, const char *name = "One") {
        return Package(PackageFolder(region, name, build));
    }
    /** The files of a map as Navit has them after an installation, but without the list */
    static bool write(const QString &folder, const Package &map, const Key *signer = nullptr) {
        const QString place = folder + '/' + map.region() + '/' + QString::number(map.build()) + "-car";
        return map.folder.write(place) &&
               (!signer || VectorMap::Archive::writeFile(place + "/manifest.json.sig", signer->sign(map.manifest())));
    }
    /** @brief Install maps there without a program */
    static bool install(const QString &folder, const std::vector<Package> &maps) {
        const Key navit = Key::example(1);
        InstalledMaps list = InstalledMaps::read(folder);
        for (const Package &map : maps) {
            if (!write(folder, map, &navit)) return false;
            list.regions[map.region()].active = QString::number(map.build()) + "-car";
        }
        return VectorMap::Archive::writeFile(folder + "/installed.json", list.toJson());
    }
    bool installTwo() const {
        return install(m_places.inner, {package("xx-one"), package("xx-two", first_build, "Two")});
    }

    /** The names in the maps that a start of the program would open now */
    static QStringList namesIn(const QString &folder) {
        QStringList ret;
        const MapCollection maps = MapCollection::open({{.type = "package", .path = folder}});
        MapCursor cursor(maps.maps(), {.order = 14});
        while (MapItem *item = cursor.next()) ret << item->text(attr_label);
        ret.sort();
        return ret;
    }
    QStringList names() const { return namesIn(m_places.used()); }
    /** All files and folders there, without the last list and what a running program has */
    static QStringList all(const QString &folder) {
        QStringList ret;
        QDirIterator files(
            folder, QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
            QDirIterator::Subdirectories);
        while (files.hasNext()) {
            const QString name = files.next().mid(folder.size() + 1);
            if (name != "installed.json.last" && name != "installed.lock") ret << name;
        }
        ret.sort();
        return ret;
    }
    static QStringList filesOfTwo() {
        QStringList ret{"installed.json"};
        for (const QString &region : {QString("xx-one"), QString("xx-two")}) {
            const QString folder = region + "/2026110101-car";
            ret << region << folder;
            for (const char *file :
                 {"manifest.json", "manifest.json.sig", "routing.tar", "search.sqlite", "tiles.pmtiles"})
                ret << folder + '/' + file;
        }
        return ret;
    }

    /** One bit is another one, like on a bad card */
    static bool damage(const QString &name) {
        QFile file(name);
        char byte = 0;
        if (!file.open(QIODevice::ReadWrite) || !file.seek(file.size() / 2) || !file.getChar(&byte)) return false;
        return file.seek(file.size() / 2) && file.putChar(byte ^ 1);
    }

    /** Wait until it has looked for the drives once more */
    static bool look(MapManager &manager) {
        QSignalSpy looks(&manager, &MapManager::filesChanged);
        manager.lookForFiles(true);
        return QTest::qWaitFor([&] { return !looks.isEmpty() && !manager.isLookingForFiles(); }, long_time);
    }
    std::unique_ptr<LiveProgram> start(const MapManagerOptions &options) const {
        auto ret = std::make_unique<LiveProgram>(m_places.used(), options);
        const bool is_ready = QTest::qWaitFor([&] { return ret->manager->isLoaded(); }, long_time);
        return is_ready && look(*ret->manager) ? std::move(ret) : nullptr;
    }
    std::unique_ptr<LiveProgram> start() const { return start(m_places.optionsNow()); }
    /** Until the program uses the other maps and the last ones are deleted */
    void waitForMove(LiveProgram &program, const QString &folder) const {
        QTRY_VERIFY2_WITH_TIMEOUT(
            !program.manager->move() && is_moved(m_places) && program.manager->folder() == folder && program.isReady(),
            qPrintable(program.manager->moveProblem().text()), long_time);
        QCOMPARE(m_places.used(), folder);
    }
    static QString placeOfTheMaps(const MapManager &manager) {
        for (const MapPlace &place : manager.places()) {
            if (place.is_used) return place.folder + (place.is_there ? "" : " isn't there");
        }
        return "nowhere";
    }

    static bool makeLink(const QString &target, const QString &name) {
#ifdef Q_OS_WIN
        QProcess process;
        process.start("cmd", {"/c", "mklink", "/J", QDir::toNativeSeparators(name), QDir::toNativeSeparators(target)});
        return process.waitForFinished(long_time) && process.exitCode() == 0;
#else
        return QFile::link(target, name);
#endif
    }
    static bool removeLink(const QString &name) {
#ifdef Q_OS_WIN
        return QDir().rmdir(name);
#else
        return QFile::remove(name);
#endif
    }
    /** The card is only a link to another folder then, so it can be pulled out while files are open */
    bool plugIn() const {
        return QDir().mkpath(m_dir->filePath("disk")) && makeLink(m_dir->filePath("disk"), m_places.card);
    }
    bool pullOut() const { return removeLink(m_places.card); }

    static bool copyFolder(const QString &from, const QString &to) {
        std::error_code error;
        std::filesystem::copy(
            QFileInfo(from).filesystemFilePath(), QFileInfo(to).filesystemFilePath(),
            std::filesystem::copy_options::recursive, error);
        return !error;
    }

    /** End at each step, start again, and look whether all maps are there at every moment */
    void killAtEveryStep(const QString &target) {
        const QString first = m_dir->filePath("first"), now = m_places.root;
        QVERIFY(QDir().rename(now, first));
        QStringList steps;
        const QStringList expected{"One", "Two"};
        for (int step = 1;; step++) {
            QVERIFY(step < 1000);
            QVERIFY(QDir(now).removeRecursively() && copyFolder(first, now));
            QProcess process;
            process.start(
                QCoreApplication::applicationFilePath(), {"--until-killed", now, target, QString::number(step)});
            QVERIFY(process.waitForStarted());
            QTRY_COMPARE_WITH_TIMEOUT(process.state(), QProcess::NotRunning, long_time);
            const bool is_ready = process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
            steps << process.readAllStandardOutput();
            const QByteArray place = QByteArray::number(step) + ' ' + steps.last().toLatin1();
            if (!is_ready) QVERIFY2(!steps.last().isEmpty(), place + process.readAllStandardError());

            QVERIFY2(names() == expected, place + ": " + names().join(' ').toLatin1());
            const QString folder = target == "card" ? m_places.on_card : m_places.inner,
                          other = target == "card" ? m_places.inner : m_places.on_card;
            {
                /* it goes on by itself, unless it didn't even remember that */
                const bool has_begun =
                    !MapSettings::read(m_places.settings).moving_to.isEmpty() || m_places.used() == folder;
                const std::unique_ptr<LiveProgram> program = start();
                QVERIFY(program);
                if (!has_begun) QVERIFY2(program->manager->moveTo(folder), place);
                waitForMove(*program, folder);
                if (QTest::currentTestFailed()) qWarning() << place;
                QCOMPARE(program->builds(), QStringList({"xx-one 2026110101", "xx-two 2026110101"}));
            }
            QVERIFY2(names() == expected, place);
            QVERIFY2(all(folder) == filesOfTwo(), place + ": " + all(folder).join(' ').toLatin1());
            QVERIFY2(!QFileInfo::exists(other), place + ": " + all(other).join(' ').toLatin1());
            if (is_ready) break;
        }
        qInfo() << steps.size() - 1 << "steps:" << steps;
        QVERIFY(steps.size() > 30);
    }

   private slots:
    void initTestCase() {
        qputenv("LC_ALL", "C");
        QVERIFY(MapFixture::init());
    }
    void init() {
        m_dir = std::make_unique<QTemporaryDir>();
        QVERIFY(m_dir->isValid());
        m_places = Places{m_dir->filePath("all")};
        QVERIFY(QDir().mkpath(m_places.root));
    }

    void movesAllMapsAndBack() {
        QVERIFY(installTwo() && QDir().mkpath(m_places.card));
        const std::unique_ptr<LiveProgram> program = start();
        QVERIFY(program);
        MapManager &manager = *program->manager;
        QTRY_VERIFY_WITH_TIMEOUT(program->isReady(), long_time);
        std::vector<MapPlace> places = manager.places();
        QCOMPARE(places.size(), 2u);
        QVERIFY(places[0].is_used && places[0].is_there && places[0].name.isEmpty() && places[0].free > 0);
        QCOMPARE(places[1].folder, m_places.on_card);
        QCOMPARE(places[1].name, "CARD");
        QCOMPARE(places[1].free, card_size);
        QCOMPARE(places[1].missing, 0);
        QVERIFY(!places[1].is_used && places[1].is_there);
        QVERIFY(!manager.moveTo(m_places.inner) && !manager.moveTo(m_places.card));

        QSignalSpy folders(&manager, &MapManager::folderChanged), ready(&manager, &MapManager::installed),
            moves(&manager, &MapManager::moveChanged);
        for (const QString &folder : {m_places.on_card, m_places.inner}) {
            folders.clear();
            QVERIFY(manager.moveTo(folder));
            QVERIFY(manager.move() && !manager.canMove() && !manager.moveTo(folder));
            QCOMPARE(manager.move()->name, folder == m_places.on_card ? "CARD" : "");
            QCOMPARE(int(program->state()), int(MapState::Installed));
            waitForMove(*program, folder);
            if (QTest::currentTestFailed()) return;
            QCOMPARE(folders.size(), 1);
            QCOMPARE(folders[0][0].toString(), folder);
            QCOMPARE(all(folder), filesOfTwo());
            QCOMPARE(namesIn(folder), QStringList({"One", "Two"}));
            QVERIFY(!QFileInfo::exists(folder == m_places.inner ? m_places.on_card : m_places.inner));
            QVERIFY(QFileInfo(m_places.card).isDir());
            for (const QString &used : program->used()) QVERIFY2(used.startsWith(folder), qPrintable(used));
            QCOMPARE(program->used().size(), 2);
            QVERIFY(look(manager));
            QCOMPARE(placeOfTheMaps(manager), folder);
        }
        QVERIFY(moves.size() >= 4);
        /* they are the same maps, and nobody was ever told that one is gone */
        QCOMPARE(ready.size(), 0);
        QCOMPARE(program->notices, QStringList());
        QVERIFY(!manager.moveProblem());
    }

    void isKilledWhileItMovesToACard() {
        QVERIFY(installTwo() && QDir().mkpath(m_places.card));
        killAtEveryStep("card");
    }
    void isKilledWhileItMovesBack() {
        QVERIFY(install(m_places.on_card, {package("xx-one"), package("xx-two", first_build, "Two")}));
        MapSettings settings;
        settings.folder = m_places.on_card;
        settings.drive = "CARD";
        QVERIFY(settings.write(m_places.settings));
        killAtEveryStep("inner");
    }

    /** The end of the program isn't a wish of the user */
    void goesOnAfterARestart() {
        QVERIFY(installTwo() && QDir().mkpath(m_places.card));
        std::atomic<int> writes = 0;
        MapManagerOptions options = m_places.options();
        std::unique_ptr<LiveProgram> program;
        QSemaphore is_writing, may_go_on;
        options.store.before_write = [&] {
            if (writes++ == 3) {
                is_writing.release();
                may_go_on.acquire();
            }
            return true;
        };
        program = start(options);
        QVERIFY(program && program->manager->moveTo(m_places.on_card));
        QVERIFY(is_writing.tryAcquire(1, long_time));
        /* the program only waits for the next part */
        std::unique_ptr<QThread> helper(QThread::create([&] {
            QThread::msleep(50);
            may_go_on.release();
        }));
        helper->start();
        program.reset();
        QVERIFY(helper->wait());
        QCOMPARE(m_places.used(), m_places.inner);
        QCOMPARE(MapSettings::read(m_places.settings).moving_to, m_places.on_card);

        program = start();
        QVERIFY(program);
        waitForMove(*program, m_places.on_card);
        QCOMPARE(all(m_places.on_card), filesOfTwo());
    }

    void canBeCancelledAtEveryStep() {
        QVERIFY(installTwo() && QDir().mkpath(m_places.card));
        std::atomic<int> left = 0;
        MapManager *manager = nullptr;
        MapManagerOptions options = m_places.options();
        options.store.at_step = [&](const char *) {
            if (left-- == 1)
                QMetaObject::invokeMethod(manager, [&] { manager->cancelMove(); }, Qt::BlockingQueuedConnection);
        };
        const std::unique_ptr<LiveProgram> program = start(options);
        QVERIFY(program);
        manager = program->manager.get();
        QTRY_VERIFY_WITH_TIMEOUT(program->isReady(), long_time);
        int cancelled = 0;
        for (int step = 1;; step++) {
            QVERIFY(step < 200);
            left = step;
            QVERIFY(manager->moveTo(m_places.on_card));
            QTRY_VERIFY_WITH_TIMEOUT(!manager->move(), long_time);
            QVERIFY(!manager->moveProblem());
            QCOMPARE(names(), QStringList({"One", "Two"}));
            if (manager->folder() == m_places.on_card) break;
            cancelled++;
            QCOMPARE(all(m_places.inner), filesOfTwo());
            QVERIFY2(!QFileInfo::exists(m_places.on_card), qPrintable(all(m_places.on_card).join(' ')));
            QVERIFY(is_moved(m_places));
        }
        QVERIFY(cancelled > 20);
        left = 0;
        waitForMove(*program, m_places.on_card);
        QCOMPARE(all(m_places.on_card), filesOfTwo());
    }

    /** Whatever is wrong with the other card, nothing is lost */
    void staysWhereItIsIfACopyIsDamaged_data() {
        QTest::addColumn<QString>("file");
        for (const char *file : {"tiles.pmtiles", "search.sqlite", "routing.tar", "manifest.json", "manifest.json.sig"})
            QTest::newRow(file) << file;
    }
    void staysWhereItIsIfACopyIsDamaged() {
        QFETCH(const QString, file);
        QVERIFY(installTwo() && QDir().mkpath(m_places.card));
        std::atomic<int> copies = 0;
        MapManagerOptions options = m_places.options();
        options.store.at_step = [&](const char *step) {
            /* only the second map */
            if (step != QByteArray("check a copy") || copies++ != 1) return;
            QDirIterator files(m_places.on_card, {file}, QDir::Files, QDirIterator::Subdirectories);
            while (files.hasNext()) {
                const QString name = files.next();
                if (name.contains("xx-two")) QVERIFY(damage(name));
            }
        };
        const std::unique_ptr<LiveProgram> program = start(options);
        QVERIFY(program);
        MapManager &manager = *program->manager;
        QTRY_VERIFY_WITH_TIMEOUT(program->isReady(), long_time);
        QVERIFY(manager.moveTo(m_places.on_card));
        QTRY_VERIFY_WITH_TIMEOUT(!manager.move(), long_time);
        QCOMPARE(copies, 2);
        QCOMPARE(int(manager.moveProblem().failure), int(MapFailure::DamagedCopy));
        QCOMPARE(manager.moveProblem().detail, "xx-two");
        QCOMPARE(names(), QStringList({"One", "Two"}));
        QCOMPARE(all(m_places.inner), filesOfTwo());
        QVERIFY2(!QFileInfo::exists(m_places.on_card), qPrintable(all(m_places.on_card).join(' ')));
        QVERIFY(is_moved(m_places));
        /* it was only once */
        QVERIFY(manager.moveTo(m_places.on_card));
        waitForMove(*program, m_places.on_card);
        QCOMPARE(all(m_places.on_card), filesOfTwo());
    }

    /** The user can take it with him, and load it again there */
    void movesAMapThatWasDamagedBefore() {
        QVERIFY(installTwo() && QDir().mkpath(m_places.card));
        QVERIFY(damage(m_places.inner + "/xx-two/2026110101-car/routing.tar"));
        const std::unique_ptr<LiveProgram> program = start();
        QVERIFY(program && program->manager->moveTo(m_places.on_card));
        waitForMove(*program, m_places.on_card);
        QCOMPARE(all(m_places.on_card), filesOfTwo());
    }

    /** It takes as long to read the copies as to write them, so that is a part of the progress */
    void showsHowFarItIs() {
        QVERIFY(installTwo() && QDir().mkpath(m_places.card));
        std::vector<std::pair<qint64, qint64>> before_checks;
        std::atomic<bool> is_moving = false;
        std::pair<qint64, qint64> last;
        MapStoreOptions store_options = m_places.options().store;
        store_options.at_step = [&](const char *step) {
            if (is_moving && step == QByteArray("check a copy")) before_checks.push_back(last);
        };
        MapStore source(m_places.inner, m_places.options().store), target(m_places.on_card, store_options);
        QVERIFY(source.open() == MapFailure::None && QDir().mkpath(m_places.on_card));
        is_moving = true;
        MapWatcher watcher;
        watcher.progress = [&](qint64 done, qint64 total) {
            QVERIFY(done >= last.first && done <= total);
            last = {done, total};
        };
        const MapProblem problem = target.takeMapsFrom(source, false, watcher);
        QVERIFY2(!problem, qPrintable(problem.text()));
        QCOMPARE(last.first, last.second);
        QCOMPARE(before_checks.size(), 2u);
        QVERIFY(before_checks[0].first > 0 && before_checks[0].first < before_checks[0].second / 2);
        QVERIFY(before_checks[1].first > before_checks[1].second / 2);
        QVERIFY(before_checks[1].first < before_checks[1].second);
    }

    void staysWhereItIsIfTheDiskIsFull() {
        QVERIFY(installTwo() && QDir().mkpath(m_places.card));
        std::atomic<qint64> free = 1000;
        std::atomic<int> writes = -1;
        MapManagerOptions options = m_places.options();
        options.store.free_space = [&] { return free.load(); };
        options.store.before_write = [&] { return writes < 0 || writes-- > 0; };
        const std::unique_ptr<LiveProgram> program = start(options);
        QVERIFY(program);
        MapManager &manager = *program->manager;
        QVERIFY(manager.moveTo(m_places.on_card));
        QTRY_VERIFY_WITH_TIMEOUT(!manager.move(), long_time);
        QCOMPARE(int(manager.moveProblem().failure), int(MapFailure::NoSpace));
        QVERIFY(manager.moveProblem().missing > 1000);
        /* somebody else has filled it */
        free = card_size;
        for (const int parts : {0, 1, 5}) {
            writes = parts;
            QVERIFY(manager.moveTo(m_places.on_card));
            QTRY_VERIFY_WITH_TIMEOUT(!manager.move(), long_time);
            QCOMPARE(int(manager.moveProblem().failure), int(MapFailure::WriteError));
            QCOMPARE(names(), QStringList({"One", "Two"}));
            QVERIFY(!QFileInfo::exists(m_places.on_card));
        }
        writes = -1;
        QVERIFY(manager.moveTo(m_places.on_card));
        QVERIFY(!manager.moveProblem());
        waitForMove(*program, m_places.on_card);
    }

    /** The one that gets the maps, at every part that is written */
    void cardIsPulledOutWhileItGetsTheMaps() {
        QVERIFY(installTwo() && plugIn());
        std::atomic<int> writes = -1;
        MapManagerOptions options = m_places.options();
        options.store.before_write = [&] {
            if (writes < 0 || writes-- > 0) return true;
            pullOut();
            return false;
        };
        const std::unique_ptr<LiveProgram> program = start(options);
        QVERIFY(program);
        MapManager &manager = *program->manager;
        for (const int parts : {0, 3, 6}) {
            writes = parts;
            QVERIFY(manager.moveTo(m_places.on_card));
            QTRY_VERIFY_WITH_TIMEOUT(!manager.move(), long_time);
            QVERIFY(manager.moveProblem());
            QCOMPARE(names(), QStringList({"One", "Two"}));
            QCOMPARE(m_places.used(), m_places.inner);
            QCOMPARE(int(program->state()), int(MapState::Installed));
            QVERIFY(!QFileInfo::exists(m_places.card));
            QVERIFY(!manager.moveTo(m_places.on_card) || QTest::qWaitFor([&] { return !manager.move(); }, long_time));
            QVERIFY(!QFileInfo::exists(m_places.card));
            QVERIFY(plugIn() && look(manager));
        }
        /* what was left there is used or deleted */
        writes = -1;
        QVERIFY(manager.moveTo(m_places.on_card));
        waitForMove(*program, m_places.on_card);
        QCOMPARE(all(m_places.on_card), filesOfTwo());
    }

    /** The one that has them until now */
    void cardIsPulledOutWhileItIsRead() {
        QVERIFY(plugIn() && install(m_places.on_card, {package("xx-one"), package("xx-two", first_build, "Two")}));
        MapSettings settings;
        settings.folder = m_places.on_card;
        settings.drive = "CARD";
        QVERIFY(settings.write(m_places.settings));
        std::atomic<int> reads = 4;
        MapManagerOptions options = m_places.optionsNow();
        options.store.before_read = [&] {
            if (reads < 0 || reads-- > 0) return true;
            pullOut();
            return false;
        };
        const std::unique_ptr<LiveProgram> program = start(options);
        QVERIFY(program);
        MapManager &manager = *program->manager;
        QTRY_VERIFY_WITH_TIMEOUT(program->isReady(), long_time);
        QVERIFY(manager.moveTo(m_places.inner));
        QTRY_VERIFY_WITH_TIMEOUT(!manager.move(), long_time);
        QCOMPARE(int(manager.moveProblem().failure), int(MapFailure::NoStorage));
        QCOMPARE(m_places.used(), m_places.on_card);
        QVERIFY(!QFileInfo::exists(m_places.inner));
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state()), int(MapState::Missing), long_time);
        QVERIFY(plugIn());
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state()), int(MapState::Installed), long_time);
        QTRY_COMPARE_WITH_TIMEOUT(program->builds().size(), 2, long_time);
        QCOMPARE(names(), QStringList({"One", "Two"}));
    }

    /** What the user has put there is copied too, but only he may delete it */
    void leavesWhatTheUserHasPutThere() {
        QVERIFY(install(m_places.inner, {package("xx-one")}) && QDir().mkpath(m_places.card));
        QVERIFY(write(m_places.inner, package("xx-two", first_build, "Two")));
        QVERIFY(VectorMap::Archive::writeFile(m_places.inner + "/xx-one/2026110101-car/notes.txt", "mine"));
        const std::unique_ptr<LiveProgram> program = start();
        QVERIFY(program);
        MapManager &manager = *program->manager;
        QVERIFY(program->region("xx-two").is_by_hand);
        QVERIFY(manager.moveTo(m_places.on_card));
        waitForMove(*program, m_places.on_card);
        QCOMPARE(names(), QStringList({"One", "Two"}));
        QVERIFY(!program->region("xx-two").is_by_hand);
        QVERIFY(program->region("xx-two").is_foreign && !program->region("xx-one").is_foreign);
        QCOMPARE(namesIn(m_places.inner), QStringList("Two"));
        const QStringList left = all(m_places.inner).filter("notes.txt");
        QCOMPARE(left.size(), 1);
        QCOMPARE(all(m_places.on_card).filter("notes.txt"), QStringList());
    }

    /** Two cards can have the same maps */
    void keepsTheNewestMapOfBoth() {
        QVERIFY(
            install(m_places.inner, {package("xx-one", second_build, "New"), package("xx-two", first_build, "Two")}));
        QVERIFY(install(
            m_places.on_card, {package("xx-one", first_build, "One"), package("xx-two", second_build, "Newer"),
                               package("xx-three", first_build, "Three")}));
        const std::unique_ptr<LiveProgram> program = start();
        QVERIFY(program && program->manager->moveTo(m_places.on_card));
        waitForMove(*program, m_places.on_card);
        QCOMPARE(names(), QStringList({"New", "Newer", "Three"}));
        QVERIFY(!QFileInfo::exists(m_places.inner));
        QCOMPARE(
            QDir(m_places.on_card + "/xx-one").entryList(QDir::Dirs | QDir::NoDotAndDotDot),
            QStringList("2026120101-car"));
        QCOMPARE(
            QDir(m_places.on_card + "/xx-two").entryList(QDir::Dirs | QDir::NoDotAndDotDot),
            QStringList("2026120101-car"));
    }

    void neverPrefersAWorseMap_data() {
        QTest::addColumn<QString>("fault");
        QTest::addColumn<qint64>("build");
        for (const char *fault : {"tiles only", "lost files", "short file", "changed bytes"}) {
            QTest::addRow("%s", fault) << fault << first_build;
            QTest::addRow("%s, newer", fault) << fault << second_build;
        }
    }
    /** The card has the same or a newer map from an earlier time, but that one isn't complete */
    void neverPrefersAWorseMap() {
        QFETCH(const QString, fault);
        QFETCH(const qint64, build);
        QVERIFY(installTwo());
        const Key navit = Key::example(1);
        Package other = package("xx-one", build, "Card");
        QString folder = QString::number(build) + "-car";
        if (fault == "tiles only") {
            other.folder.manifest["parts"] = QJsonArray{other.folder.get("parts.0")};
            folder = QString::number(build) + "-none";
        }
        const QString place = m_places.on_card + "/xx-one/" + folder + '/';
        QVERIFY(other.folder.write(place));
        QVERIFY(VectorMap::Archive::writeFile(place + "manifest.json.sig", navit.sign(other.manifest())));
        if (fault == "tiles only" || fault == "lost files")
            QVERIFY(QFile::remove(place + "search.sqlite") && QFile::remove(place + "routing.tar"));
        if (fault == "short file") QVERIFY(QFile::resize(place + "search.sqlite", 5000));
        if (fault == "changed bytes") {
            QFile file(place + "tiles.pmtiles");
            QVERIFY(file.open(QIODevice::ReadWrite) && file.seek(file.size() - 1));
            const char last = file.read(1)[0];
            QVERIFY(file.seek(file.size() - 1) && file.write(QByteArray(1, char(last ^ 1))) == 1);
        }
        InstalledMaps list;
        list.regions["xx-one"].active = folder;
        QVERIFY(VectorMap::Archive::writeFile(m_places.on_card + "/installed.json", list.toJson()));

        const std::unique_ptr<LiveProgram> program = start();
        QVERIFY(program && program->manager->moveTo(m_places.on_card));
        waitForMove(*program, m_places.on_card);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(names(), QStringList({"One", "Two"}));
        const MapRegion region = program->region();
        QCOMPARE(region.installed_build, first_build);
        QCOMPARE(region.installed_kind, "car");
        QCOMPARE(region.damaged, QStringList());
        program->manager->checkMaps();
        QTRY_VERIFY_WITH_TIMEOUT(!program->manager->isChecking(), long_time);
        QCOMPARE(program->region().damaged, QStringList());
        QVERIFY(!QFileInfo::exists(m_places.inner));
        QCOMPARE(QDir(m_places.on_card + "/xx-one").entryList(QDir::Dirs | QDir::NoDotAndDotDot).size(), 1);
    }

    /** It would be gone from the page without a word otherwise */
    void doesNotForgetABrokenMap() {
        QVERIFY(installTwo() && QDir().mkpath(m_places.card));
        QVERIFY(QFile::remove(m_places.inner + "/xx-two/2026110101-car/tiles.pmtiles"));
        const std::unique_ptr<LiveProgram> program = start();
        QVERIFY(program);
        MapManager &manager = *program->manager;
        QVERIFY(program->region("xx-two").is_broken && manager.moveTo(m_places.on_card));
        QTRY_VERIFY_WITH_TIMEOUT(!manager.move(), long_time);
        QCOMPARE(int(manager.moveProblem().failure), int(MapFailure::NotUsable));
        QCOMPARE(manager.moveProblem().detail, "xx-two");
        QCOMPARE(m_places.used(), m_places.inner);
        QVERIFY(program->region("xx-two").is_broken && !QFileInfo::exists(m_places.on_card));
        QVERIFY(manager.remove("xx-two"));
        QTRY_VERIFY_WITH_TIMEOUT(manager.regions().size() == 1 && manager.canMove(), long_time);
        QVERIFY(manager.moveTo(m_places.on_card));
        waitForMove(*program, m_places.on_card);
        QCOMPARE(names(), QStringList("One"));
    }

    void movesAgainBeforeTheLastPlaceIsEmpty_data() {
        QTest::addColumn<bool>("is_cancelled");
        QTest::newRow("moved") << false;
        QTest::newRow("cancelled") << true;
    }
    /** The program still has the maps of the first place open then, and they have to be deleted later */
    void movesAgainBeforeTheLastPlaceIsEmpty() {
        QFETCH(const bool, is_cancelled);
        const QString other = m_dir->filePath("other"), on_other = other + "/navit-maps";
        QVERIFY(installTwo() && QDir().mkpath(m_places.card) && QDir().mkpath(other));
        MapManager *manager = nullptr;
        std::atomic<bool> cancels = false;
        MapManagerOptions options = m_places.options();
        options.store.before_write = [&] {
            if (cancels.exchange(false))
                QMetaObject::invokeMethod(manager, [&] { manager->cancelMove(); }, Qt::BlockingQueuedConnection);
            return true;
        };
        options.drives = [card = m_places.card, other] {
            return std::vector<StorageDrive>{
                {.folder = card, .name = "CARD", .free = card_size, .size = card_size},
                {.folder = other, .name = "OTHER", .free = card_size, .size = card_size}};
        };
        const std::unique_ptr<LiveProgram> program = start(options);
        QVERIFY(program);
        manager = program->manager.get();
        QTRY_VERIFY_WITH_TIMEOUT(program->isReady(), long_time);
        program->obstacle = MapSwapState::Maneuver;
        QVERIFY(manager->moveTo(m_places.on_card));
        QTRY_VERIFY_WITH_TIMEOUT(!manager->move() && manager->folder() == m_places.on_card, long_time);
        QCOMPARE(all(m_places.inner), filesOfTwo());
        cancels = is_cancelled;
        QVERIFY(manager->moveTo(on_other));
        QTRY_VERIFY_WITH_TIMEOUT(!manager->move(), long_time);
        QCOMPARE(manager->folder(), is_cancelled ? m_places.on_card : on_other);
        QCOMPARE(all(m_places.inner), filesOfTwo());
        program->obstacle = MapSwapState::Done;
        program->swapper->request();
        waitForMove(*program, is_cancelled ? m_places.on_card : on_other);
        QVERIFY2(!QFileInfo::exists(m_places.inner), qPrintable(all(m_places.inner).join(' ')));
        QVERIFY(!QFileInfo::exists(is_cancelled ? on_other : m_places.on_card));
        QCOMPARE(names(), QStringList({"One", "Two"}));
    }

    /** The user has said no, and closes the program before the disk has noticed it */
    void staysCancelledAfterARestart() {
        QVERIFY(installTwo() && QDir().mkpath(m_places.card));
        QSemaphore is_writing, may_go_on;
        std::atomic<bool> waits = true;
        MapManagerOptions options = m_places.options();
        options.store.before_write = [&] {
            if (waits.exchange(false)) {
                is_writing.release();
                may_go_on.acquire();
            }
            return true;
        };
        std::unique_ptr<LiveProgram> program = start(options);
        QVERIFY(program && program->manager->moveTo(m_places.on_card));
        QVERIFY(is_writing.tryAcquire(1, long_time));
        program->manager->cancelMove();
        std::unique_ptr<QThread> helper(QThread::create([&] {
            QThread::msleep(50);
            may_go_on.release();
        }));
        helper->start();
        program.reset();
        QVERIFY(helper->wait());
        QCOMPARE(MapSettings::read(m_places.settings).moving_to, QString());
        QVERIFY(!QFileInfo::exists(m_places.on_card));
        program = start();
        QVERIFY(program && !program->manager->move());
        QCOMPARE(program->manager->folder(), m_places.inner);
    }

    /** As long as the program has the last ones open, for example for the route */
    void keepsWhatIsStillUsed() {
        QVERIFY(installTwo() && QDir().mkpath(m_places.card));
        std::unique_ptr<LiveProgram> program = start();
        QVERIFY(program);
        QTRY_VERIFY_WITH_TIMEOUT(program->isReady(), long_time);
        program->obstacle = MapSwapState::Maneuver;
        QVERIFY(program->manager->moveTo(m_places.on_card));
        QTRY_COMPARE_WITH_TIMEOUT(program->manager->folder(), m_places.on_card, long_time);
        QTRY_COMPARE_WITH_TIMEOUT(int(program->manager->swap()), int(MapSwapState::Maneuver), long_time);
        QCOMPARE(all(m_places.inner), filesOfTwo());
        QCOMPARE(MapSettings::read(m_places.settings).moved_from, QStringList(m_places.inner));
        /* and after a restart it can delete them, although it never had them open */
        program.reset();
        program = start();
        QVERIFY(program);
        waitForMove(*program, m_places.on_card);
        QVERIFY(!QFileInfo::exists(m_places.inner));
        QCOMPARE(all(m_places.on_card), filesOfTwo());
    }

    void knowsWhatIsOnAMissingCard() {
        QVERIFY(plugIn() && installTwo());
        {
            const std::unique_ptr<LiveProgram> program = start();
            QVERIFY(program && program->manager->moveTo(m_places.on_card));
            waitForMove(*program, m_places.on_card);
            if (QTest::currentTestFailed()) return;
        }
        QVERIFY(pullOut());
        const std::unique_ptr<LiveProgram> program = start();
        QVERIFY(program);
        MapManager &manager = *program->manager;
        const auto isMissing = [&] {
            return manager.isStorageMissing() && program->state("xx-one") == MapState::Missing &&
                   program->state("xx-two") == MapState::Missing;
        };
        QVERIFY(isMissing());
        QCOMPARE(manager.regions().size(), 2u);
        const MapRegion region = program->region("xx-two");
        QCOMPARE(region.names.at("en"), "Two");
        QCOMPARE(region.installed_build, first_build);
        QVERIFY(region.installed_size > 0 && !region.can_install && !region.is_wanted);
        QVERIFY(!manager.remove("xx-two"));
        QCOMPARE(placeOfTheMaps(manager), m_places.on_card + " isn't there");
        QCOMPARE(manager.places().back().name, "CARD");
        QVERIFY(!QFileInfo::exists(m_places.card));

        /* and they are back with it, as often as somebody does that */
        for (int i = 0; i < 2; i++) {
            QVERIFY(plugIn());
            QTRY_VERIFY_WITH_TIMEOUT(program->builds().size() == 2 && program->isReady(), long_time);
            QCOMPARE(int(program->state("xx-two")), int(MapState::Installed));
            QVERIFY(!manager.problem() && !manager.isStorageMissing());
            QVERIFY(pullOut());
            QTRY_VERIFY_WITH_TIMEOUT(isMissing() && program->builds().isEmpty(), long_time);
        }
        QVERIFY(plugIn());
        QTRY_VERIFY_WITH_TIMEOUT(program->isReady() && program->builds().size() == 2, long_time);
        QCOMPARE(all(m_places.on_card), filesOfTwo());
    }

    /** It has nothing to do with the maps from before, so none of them is missing there */
    void startsWithAnotherFolderOfTheConfiguration() {
        QVERIFY(installTwo());
        QVERIFY(start()); /* to know what is there */
        QCOMPARE(MapSettings::read(m_places.settings).maps.size(), 2u);
        const QString other = m_dir->filePath("other/maps"), path = m_places.card + "/three.waypack";
        const Key navit = Key::example(1);
        QVERIFY(QDir().mkpath(other) && QDir().mkpath(m_places.card));
        QVERIFY(VectorMap::Archive::writeFile(path, tar(waypack(package("xx-three", first_build, "Three"), &navit))));
        MapManagerOptions options = m_places.options();
        options.inner_folder.clear();
        options.store.may_create_folder = false;
        LiveProgram program(other, options);
        MapManager &manager = *program.manager;
        QTRY_VERIFY_WITH_TIMEOUT(manager.isLoaded(), long_time);
        QVERIFY(look(manager));
        QVERIFY(!manager.isStorageMissing() && !manager.problem() && manager.regions().empty());
        QVERIFY(manager.installFile(path));
        QTRY_COMPARE_WITH_TIMEOUT(int(program.state("xx-three")), int(MapState::Installed), long_time);
    }

    static bool writeList(const QString &folder, const InstalledMaps &list) {
        return QDir().mkpath(folder) && VectorMap::Archive::writeFile(folder + "/installed.json", list.toJson());
    }

    /** Its list says that the user wants them, but that was somebody else */
    void asksBeforeItUsesMapsOfOthers() {
        const Key stranger = Key::example(2);
        const Package foreign = package("xx-one", second_build, "Other");
        QVERIFY(installTwo() && write(m_places.on_card, foreign, &stranger));
        const QString place = m_places.on_card + "/xx-one/2026120101-car";
        QVERIFY(VectorMap::Archive::writeFile(place + "/manifest.json.pub", stranger.open));
        InstalledMaps list;
        list.regions["xx-one"].active = "2026120101-car";
        list.regions["xx-one"].accepted.key = stranger.open.toHex();
        QVERIFY(writeList(m_places.on_card, list));
        const QStringList before = all(m_places.on_card);

        const std::unique_ptr<LiveProgram> program = start();
        QVERIFY(program);
        MapManager &manager = *program->manager;
        std::vector<PlacedMap> maps = manager.unknownMapsAt(m_places.on_card);
        QCOMPARE(maps.size(), 1u);
        QCOMPARE(maps[0].region, "xx-one");
        QCOMPARE(maps[0].build, second_build);
        QCOMPARE(maps[0].key, stranger.open.toHex());
        /* nobody has asked, or it was about another map */
        for (const QByteArrayList &accepted : {QByteArrayList(), QByteArrayList({"0123"})}) {
            QVERIFY(manager.moveTo(m_places.on_card, accepted));
            QTRY_VERIFY_WITH_TIMEOUT(!manager.move(), long_time);
            QCOMPARE(int(manager.moveProblem().failure), int(MapFailure::OtherMaps));
            QCOMPARE(m_places.used(), m_places.inner);
            QCOMPARE(names(), QStringList({"One", "Two"}));
            QCOMPARE(all(m_places.on_card), before);
        }
        QVERIFY(manager.moveTo(m_places.on_card, {maps[0].manifest}));
        waitForMove(*program, m_places.on_card);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(names(), QStringList({"Other", "Two"}));
        QVERIFY(program->region().is_foreign);
        QVERIFY(look(manager));
        QVERIFY(manager.unknownMapsAt(m_places.inner).empty());

        /* it is a known maker now */
        QVERIFY(manager.moveTo(m_places.inner));
        waitForMove(*program, m_places.inner);
        QVERIFY(write(m_places.on_card, package("xx-three", first_build, "Three"), &stranger));
        QVERIFY(VectorMap::Archive::writeFile(
            m_places.on_card + "/xx-three/2026110101-car/manifest.json.pub", stranger.open));
        QVERIFY(look(manager));
        QCOMPARE(manager.mapsAt(m_places.on_card).size(), 1u);
        QVERIFY(manager.unknownMapsAt(m_places.on_card).empty());
        QVERIFY(manager.moveTo(m_places.on_card));
        waitForMove(*program, m_places.on_card);
        QCOMPARE(names(), QStringList({"Other", "Three", "Two"}));
    }

    /** Every way to have one there: listed, copied by hand, kept as a reserve, or with a key that didn't sign it */
    void noticesEachMapOfOthers_data() {
        QTest::addColumn<QString>("kind");
        for (const char *kind : {"active", "by hand", "previous", "garbage", "wanted", "wrong key"})
            QTest::newRow(kind) << kind;
    }
    void noticesEachMapOfOthers() {
        QFETCH(const QString, kind);
        QVERIFY(installTwo());
        const Key navit = Key::example(1), stranger = Key::example(2);
        const Package foreign = package("xx-three", second_build, "Other");
        QVERIFY(write(m_places.on_card, foreign, kind == "wrong key" ? &stranger : nullptr));
        const QString name = "2026120101-car";
        InstalledMaps list;
        InstalledRegion &entry = list.regions["xx-three"];
        entry.accepted.manifest = sha256(foreign.manifest());
        if (kind == "active" || kind == "wrong key") entry.active = name;
        if (kind == "previous") entry.previous << name;
        if (kind == "garbage") entry.garbage << name;
        if (kind == "wanted") {
            entry.wanted = WantedMap{.folder = name, .build = second_build, .kind = "car"};
            entry.wanted->manifest = QUrl("https://example.org/manifest.json");
            entry.wanted->manifest_sha256 = sha256(foreign.manifest());
            entry.wanted->is_accepted = true;
        }
        if (kind == "previous" || kind == "garbage") {
            QVERIFY(write(m_places.on_card, package("xx-three", first_build, "Three"), &navit));
            entry.active = "2026110101-car";
        }
        if (kind == "wrong key") {
            const QString file = m_places.on_card + "/xx-three/" + name + "/manifest.json.pub";
            QVERIFY(VectorMap::Archive::writeFile(file, navit.open));
        }
        if (kind != "by hand") QVERIFY(writeList(m_places.on_card, list));
        const std::unique_ptr<LiveProgram> program = start();
        QVERIFY(program);
        MapManager &manager = *program->manager;
        const std::vector<PlacedMap> maps = manager.unknownMapsAt(m_places.on_card);
        QCOMPARE(maps.size(), 1u);
        QVERIFY(maps[0].key.isEmpty() && maps[0].manifest == sha256(foreign.manifest()));
        QVERIFY(manager.moveTo(m_places.on_card));
        QTRY_VERIFY_WITH_TIMEOUT(!manager.move(), long_time);
        QCOMPARE(int(manager.moveProblem().failure), int(MapFailure::OtherMaps));
        QCOMPARE(names(), QStringList({"One", "Two"}));
    }

    /** What it was about to load, from whatever address */
    void loadsNothingThatACardWants() {
        QVERIFY(installTwo());
        Server server;
        const Package map = package("xx-three", first_build, "Three");
        server.publish(map);
        InstalledMaps list;
        WantedMap wanted{.build = first_build, .kind = "car"};
        wanted.manifest = server.http.url("/maps/xx-three-2026110101/manifest.json");
        wanted.manifest_size = map.manifest().size();
        wanted.manifest_sha256 = sha256(map.manifest());
        wanted.is_accepted = true;
        wanted.names = {{"en", "Three"}};
        list.regions["xx-three"].wanted = wanted;
        QVERIFY(writeList(m_places.on_card, list));
        const std::unique_ptr<LiveProgram> program = start();
        QVERIFY(program && program->manager->moveTo(m_places.on_card));
        waitForMove(*program, m_places.on_card);
        QCOMPARE(program->manager->regions().size(), 2u);
        QVERIFY(!InstalledMaps::read(m_places.on_card).regions.contains("xx-three"));
        QTest::qWait(100);
        QCOMPARE(server.http.requests.size(), 0);
    }

    /** The answer of the user is still known after a power cut */
    void remembersWhichMapsWereAccepted() {
        QVERIFY(installTwo() && write(m_places.on_card, package("xx-three", first_build, "Three")));
        MapSettings settings;
        settings.moving_to = m_places.on_card;
        settings.moving_name = "CARD";
        settings.moving_accepted = {sha256(package("xx-three", first_build, "Three").manifest())};
        QVERIFY(settings.write(m_places.settings));
        const std::unique_ptr<LiveProgram> program = start();
        QVERIFY(program);
        waitForMove(*program, m_places.on_card);
        QCOMPARE(names(), QStringList({"One", "Three", "Two"}));
        QCOMPARE(MapSettings::read(m_places.settings).moving_accepted, QByteArrayList());
    }

    /** It was formatted, or it is another one. Nobody knows which, so only the user can decide it. */
    void canUseACardThatIsEmptyNow() {
        QVERIFY(plugIn() && install(m_places.on_card, {package("xx-one"), package("xx-two", first_build, "Two")}));
        MapSettings settings;
        settings.folder = m_places.on_card;
        settings.drive = "CARD";
        QVERIFY(settings.write(m_places.settings));
        const std::unique_ptr<LiveProgram> program = start();
        QVERIFY(program);
        MapManager &manager = *program->manager;
        QTRY_VERIFY_WITH_TIMEOUT(program->isReady() && program->builds().size() == 2, long_time);
        QTRY_COMPARE_WITH_TIMEOUT(MapSettings::read(m_places.settings).maps.size(), 2u, long_time);
        QVERIFY(pullOut());
        QTRY_VERIFY_WITH_TIMEOUT(manager.isStorageMissing(), long_time);
        QVERIFY(look(manager));
        QVERIFY(!manager.isStorageEmpty() && !manager.useEmptyStorage());

        QVERIFY(QDir().rename(m_dir->filePath("disk"), m_dir->filePath("first disk")) && plugIn());
        QVERIFY(look(manager));
        QVERIFY(manager.isStorageMissing() && manager.isStorageEmpty());
        QCOMPARE(int(program->state()), int(MapState::Missing));
        QVERIFY(manager.useEmptyStorage());
        QTRY_VERIFY_WITH_TIMEOUT(!manager.move(), long_time);
        QVERIFY(!manager.isStorageMissing() && !manager.problem() && !manager.moveProblem());
        QVERIFY(manager.regions().empty());
        const Key navit = Key::example(1);
        const QString path = m_places.card + "/three.waypack";
        QVERIFY(VectorMap::Archive::writeFile(path, tar(waypack(package("xx-three", first_build, "Three"), &navit))));
        QVERIFY(look(manager) && manager.installFile(path));
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state("xx-three")), int(MapState::Installed), long_time);
        /* the program knows it a moment before it is in the list on the disk */
        QTRY_COMPARE_WITH_TIMEOUT(names(), QStringList("Three"), long_time);
        QCOMPARE(m_places.used(), m_places.on_card);
        QCOMPARE(namesIn(m_dir->filePath("first disk/navit-maps")), QStringList({"One", "Two"}));
    }

    /** "The card is missing" would be wrong */
    void tellsAtTheStartThatTheCardIsEmpty() {
        QVERIFY(plugIn());
        MapSettings settings;
        settings.folder = settings.maps_folder = m_places.on_card;
        settings.maps["xx-one"] = {.names = {{"en", "One"}}, .build = first_build, .size = 42};
        QVERIFY(settings.write(m_places.settings));
        const MapManager manager(m_places.used(), m_places.optionsNow());
        QTRY_VERIFY_WITH_TIMEOUT(manager.isStorageEmpty(), long_time);
    }

    /** The same for a folder of the configuration, which can also be the empty place of a disk */
    void canUseAFolderThatIsEmptyNow() {
        MapManagerOptions options = m_places.options();
        options.inner_folder.clear();
        options.store.may_create_folder = false;
        QVERIFY(installTwo());
        QVERIFY(start(options));
        QVERIFY(QDir(m_places.inner).removeRecursively() && QDir().mkpath(m_places.inner));
        const std::unique_ptr<LiveProgram> program = start(options);
        QVERIFY(program);
        QVERIFY(program->manager->isStorageMissing() && program->manager->useEmptyStorage());
        QTRY_VERIFY_WITH_TIMEOUT(!program->manager->move(), long_time);
        QVERIFY(!program->manager->isStorageMissing() && program->manager->regions().empty());
        const MapSettings settings = MapSettings::read(m_places.settings);
        QVERIFY(settings.maps.empty() && settings.folder.isEmpty() && settings.moved_from.isEmpty());
    }

    /** How much is free there changes all the time */
    void tellsThatThereIsSpaceAgain() {
        QVERIFY(installTwo() && QDir().mkpath(m_places.card));
        std::atomic<qint64> free = 1000;
        MapManagerOptions options = m_places.options();
        options.drives = [&, card = m_places.card] {
            return std::vector<StorageDrive>{{.folder = card, .name = "CARD", .free = free, .size = card_size}};
        };
        const std::unique_ptr<LiveProgram> program = start(options);
        QVERIFY(program);
        QVERIFY(program->manager->places()[1].missing > 0);
        QSignalSpy changed(program->manager.get(), &MapManager::placesChanged);
        free = card_size;
        program->manager->lookForFiles(false);
        QTRY_COMPARE_WITH_TIMEOUT(changed.size(), 1, long_time);
        QCOMPARE(program->manager->places()[1].missing, 0);
        QCOMPARE(program->manager->places()[1].free, card_size);
    }

    /** The card is lost. Or it isn't, and comes back later. */
    void anotherPlaceCanBeUsedWithoutTheCard() {
        QVERIFY(plugIn() && install(m_places.on_card, {package("xx-one"), package("xx-two", first_build, "Two")}));
        MapSettings settings;
        settings.folder = m_places.on_card;
        settings.drive = "CARD";
        QVERIFY(settings.write(m_places.settings));
        QVERIFY(start()); /* to know what is there */
        QVERIFY(pullOut());

        std::unique_ptr<LiveProgram> program = start();
        QVERIFY(program);
        QCOMPARE(int(program->state()), int(MapState::Missing));
        QVERIFY(program->manager->moveTo(m_places.inner));
        waitForMove(*program, m_places.inner);
        QVERIFY(program->manager->regions().empty() && !program->manager->problem());
        QVERIFY(plugIn());
        QCOMPARE(namesIn(m_places.on_card), QStringList({"One", "Two"}));

        /* nothing there was touched, and they can be used again */
        program.reset();
        QVERIFY(install(m_places.inner, {package("xx-three", first_build, "Three")}));
        program = start();
        QVERIFY(program && program->manager->moveTo(m_places.on_card));
        waitForMove(*program, m_places.on_card);
        QCOMPARE(names(), QStringList({"One", "Three", "Two"}));
    }

    void offersOnlyPlacesThatMakeSense() {
        QVERIFY(installTwo());
        const QString big = m_dir->filePath("big"), little = m_dir->filePath("little"),
                      locked = m_dir->filePath("locked"), full = m_dir->filePath("full");
        for (const QString &folder : {big, little, locked, full}) QVERIFY(QDir().mkpath(folder));
        MapManagerOptions options = m_places.options();
        options.drives = [&] {
            return std::vector<StorageDrive>{
                {.folder = big, .name = "BIG", .free = card_size, .size = card_size},
                {.folder = little, .name = "LITTLE", .free = 200'000'000, .size = 200'000'000},
                {.folder = locked, .name = "LOCKED", .free = card_size, .size = card_size, .is_read_only = true},
                {.folder = full, .name = "FULL", .free = 1000, .size = card_size}};
        };
        {
            const std::unique_ptr<LiveProgram> program = start(options);
            QVERIFY(program);
            const std::vector<MapPlace> places = program->manager->places();
            QCOMPARE(places.size(), 3u);
            QCOMPARE(places[1].name, "BIG");
            QCOMPARE(places[2].name, "FULL");
            QVERIFY(places[2].missing > 0 && !places[1].missing);
        }
        /* the configuration has another folder */
        options.inner_folder.clear();
        const std::unique_ptr<LiveProgram> program = start(options);
        QVERIFY(program && program->manager->places().empty() && !program->manager->canMove());
        QVERIFY(!program->manager->moveTo(big + "/navit-maps"));
    }

    /** What is being installed knows its folder */
    void waitsForInstallations() {
        QVERIFY(installTwo() && QDir().mkpath(m_places.card));
        const Key navit = Key::example(1);
        const QString path = m_places.card + "/three.waypack";
        QVERIFY(VectorMap::Archive::writeFile(path, tar(waypack(package("xx-three", first_build, "Three"), &navit))));
        QSemaphore is_moving, may_go_on;
        MapManagerOptions options = m_places.options();
        std::atomic<bool> waits = false;
        options.store.before_write = [&] {
            if (waits.exchange(false)) {
                is_moving.release();
                may_go_on.acquire();
            }
            return true;
        };
        const std::unique_ptr<LiveProgram> program = start(options);
        QVERIFY(program);
        MapManager &manager = *program->manager;
        QVERIFY(manager.installFile(path));
        manager.pause("xx-three");
        QCOMPARE(int(program->state("xx-three")), int(MapState::Paused));
        QVERIFY(!manager.canMove() && !manager.moveTo(m_places.on_card));
        manager.cancel("xx-three");
        QTRY_VERIFY_WITH_TIMEOUT(manager.canMove(), long_time);

        waits = true;
        const auto end = qScopeGuard([&] { may_go_on.release(); });
        QVERIFY(manager.moveTo(m_places.on_card));
        QVERIFY(is_moving.tryAcquire(1, long_time));
        QVERIFY(!manager.installFile(path) && !manager.remove("xx-one"));
        manager.checkMaps();
        QVERIFY(!manager.isChecking());
        /* but everything can be used */
        QCOMPARE(namesIn(manager.folder()), QStringList({"One", "Two"}));
        may_go_on.release();
        waitForMove(*program, m_places.on_card);
        QVERIFY(look(manager) && manager.installFile(path));
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state("xx-three")), int(MapState::Installed), long_time);
        QCOMPARE(names(), QStringList({"One", "Three", "Two"}));
    }

    /** Otherwise a start at the wrong moment would forget where the maps are */
    void settingsCanBeReadWhileTheyAreWritten() {
        MapSettings settings;
        settings.folder = m_places.on_card;
        QVERIFY(settings.write(m_places.settings));
        std::atomic<bool> stop = false;
        std::atomic<int> failures = 0;
        std::thread writer([&] {
            while (!stop) failures += !settings.write(m_places.settings);
        });
        QStringList folders;
        for (int i = 0; i < 500; i++) folders << MapSettings::read(m_places.settings).folder;
        stop = true;
        writer.join();
        QCOMPARE(failures, 0);
        QCOMPARE(folders.count(m_places.on_card), 500);
    }

    void settingsSurviveARestart() {
        const QString file = m_dir->filePath("some/settings.json");
        MapSettings settings;
        settings.folder = "/media/CARD/navit-maps";
        settings.drive = "CARD";
        settings.moving_to = "/media/OTHER/navit-maps";
        settings.moving_name = "OTHER";
        settings.moving_accepted = {"0123", "4567"};
        settings.moved_from = {"/maps", "/media/LAST/navit-maps"};
        settings.maps_folder = "/media/CARD/navit-maps";
        settings.maps["xx-one"] = {.names = {{"en", "One"}, {"de", "Eins"}}, .build = first_build, .size = 42};
        QVERIFY(settings.write(file));
        QCOMPARE(MapSettings::read(file), settings);
        QVERIFY(MapSettings::canChoose("$NAVIT_MAPS_DIR"));
        QVERIFY(!MapSettings::canChoose("/media/CARD") && !MapSettings::canChoose(""));
        QCOMPARE(MapSettings::chosenFolder("/media/CARD"), "/media/CARD");
    }
};

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    const QStringList arguments = QCoreApplication::arguments();
    if (arguments.value(1) == "--until-killed" && arguments.size() == 5) return run_until_killed(arguments);
    TestMapMove test;
    return run_test_part(test);
}

#include "testMapMove.moc"
