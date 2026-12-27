/**
 * @file
 * @brief Maps in a single file on a USB stick, which can be from anybody and be pulled out at any moment
 *
 * How it goes on when the program is killed is in testMapManager.cpp.
 */

#include <algorithm>
#include <atomic>
#include <memory>

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QRandomGenerator>
#include <QSemaphore>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include "core/installed_maps.h"
#include "core/map_file.h"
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
using Condition = WaypackFile::Condition;

class TestMapFile : public QObject {
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    QString m_maps, m_stick;
    const Key m_navit = Key::example(1), m_other = Key::example(2);

    static Package package(const char *region = "xx-one", qint64 build = first_build, const char *name = "One") {
        return Package(PackageFolder(region, name, build));
    }
    /** So large that it is copied in several parts */
    static Package largePackage(qint64 build = first_build) {
        Package ret = package("xx-one", build);
        for (int i = 0; i < 500'000; i++) {
            const quint64 number = QRandomGenerator::global()->generate64();
            ret.folder.routing.append(reinterpret_cast<const char *>(&number), sizeof(number));
        }
        ret.pack();
        return ret;
    }
    QString write(const QByteArray &data, const QString &name = "one.waypack") const {
        const QString ret = m_stick + '/' + name;
        QDir().mkpath(QFileInfo(ret).path());
        return VectorMap::Archive::writeFile(ret, data) ? ret : QString();
    }
    static RegionPackageReader reader() { return RegionPackageReader::current(); }
    static MapFailure failureOf(const QString &path) { return describe_map_file(path, reader()).problem.failure; }
    /** All files and folders of the test, only the ones that begin with a name if there is one */
    QStringList all(const QString &start = {}) const {
        QStringList ret;
        QDirIterator files(
            m_dir->path(), QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
            QDirIterator::Subdirectories);
        while (files.hasNext()) {
            const QString name = files.next().mid(m_dir->path().size() + 1);
            if (name.startsWith(start)) ret << name;
        }
        ret.sort();
        return ret;
    }
    /** Look for files, and wait for the answer */
    static bool look(MapManager &manager) {
        manager.lookForFiles(true);
        return QTest::qWaitFor([&] { return manager.hasLookedForFiles() && !manager.isLookingForFiles(); }, long_time);
    }
    std::unique_ptr<Program> start() const { return start(options_for_drive(m_stick)); }
    std::unique_ptr<Program> start(const MapManagerOptions &options) const {
        auto ret = std::make_unique<Program>(m_maps, options);
        const bool is_ready = QTest::qWaitFor([&] { return ret->manager->isLoaded(); }, long_time);
        return is_ready && look(*ret->manager) ? std::move(ret) : nullptr;
    }
    void install(Program &program, const QString &path) const {
        QVERIFY(look(*program.manager));
        QVERIFY(program.manager->installFile(path));
        QTRY_VERIFY2_WITH_TIMEOUT(
            program.state() == MapState::Installed && !program.region().is_wanted,
            qPrintable(program.region().problem.text()), long_time);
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
        m_stick = m_dir->filePath("stick");
        QVERIFY(QDir().mkpath(m_stick));
    }

#pragma region Reading

    void knowsWhatIsInAFile() {
        const Package map = package();
        const QString path = write(tar(waypack(map, &m_other, false)));
        const WaypackFile file(path);
        QCOMPARE(file.condition(), Condition::Good);
        QCOMPARE(file.read("manifest.json", 1'000'000).value(), map.manifest());
        QVERIFY(!file.read("manifest.json", 10));
        QVERIFY(!file.read("search.sqlite", 1'000'000));
        for (const auto &[name, data] : map.files) QCOMPARE(file.read(name, 10'000'000).value(), data);

        const MapFile found = describe_map_file(path, reader());
        QCOMPARE(found.problem, MapProblem());
        QCOMPARE(found.size, QFileInfo(path).size());
        QCOMPARE(found.region.id, "xx-one");
        QCOMPARE(found.region.names.at("de"), "Land One");
        QCOMPARE(found.region.build, first_build);
        QCOMPARE(found.region.key, m_other.open.toHex());
        QCOMPARE(found.region.signature.size(), 128);
        QCOMPARE(found.region.manifest_sha256, sha256(map.manifest()));
        /* the routes of this package aren't required */
        QCOMPARE(found.region.kinds.size(), std::size_t(2));
        QCOMPARE(found.region.kinds[0].name, "car");
        QCOMPARE(found.region.kinds[1].name, "none");
        QVERIFY(found.region.kinds[0].download > found.region.kinds[1].download);
    }

    /** A manifest can describe several kinds of routes, but only one of them is in the file */
    void offersOnlyTheRoutesThatAreThere() {
        Package map = package();
        QJsonObject all_routes = map.folder.get("parts.2").toObject();
        all_routes["variant"] = "all";
        QJsonObject download = all_routes["download"].toObject();
        download["name"] = "routing-all.tar.zst";
        all_routes["download"] = download;
        map.folder.set("parts.3", all_routes);
        map.folder.set("parts.2.required", true);
        QCOMPARE(RegionPackage::describe(map.manifest(), "all").kinds, (QStringList{"car", "all"}));
        const MapFile found = describe_map_file(write(tar(waypack(map, &m_navit))), reader());
        QCOMPARE(found.problem, MapProblem());
        QCOMPARE(found.region.kinds.size(), std::size_t(1));
        QCOMPARE(found.region.kinds[0].name, "car");
        map.files.pop_back();
        QCOMPARE(failureOf(write(tar(waypack(map, &m_navit)))), MapFailure::DamagedFile);
    }

    /** Whoever has added it: it is never read, and nothing gets a name from it */
    void skipsEverythingElse() {
        std::vector<TarEntry> entries = waypack(package(), &m_navit);
        const std::vector<TarEntry> others{
            {"../outside.txt", "x"},
            {"/tmp/outside.txt", "x"},
            {"C:\\outside.txt", "x"},
            {"folder/", {}, '5'},
            {"folder/manifest.json", "{}"},
            {"./manifest.json", "{}"},
            {"manifest.json", {}, '2', "/etc/passwd"},
            {"tiles.pmtiles", {}, '1', "../../outside.txt"},
            {"manifest.json", {}, '3'},
            {"PaxHeader", "20 path=../outside\n", 'x'},
            {"notes.txt", QByteArray(5000, 'n')},
            {QByteArray(100, 'l'), "x"}};
        entries.insert(entries.begin() + 1, others.begin(), others.end());
        entries.insert(entries.begin(), others.begin(), others.end());
        const QString path = write(tar(entries));
        QCOMPARE(failureOf(path), MapFailure::None);
        const std::unique_ptr<Program> program = start();
        QVERIFY(program);
        const QStringList before = all("stick");
        install(*program, path);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(all("stick"), before);
        QStringList now = all();
        now.removeIf([](const QString &name) { return name.startsWith("maps") || name.startsWith("stick"); });
        QCOMPARE(now, QStringList());
        QStringList files = all("maps/xx-one/2026110101-car/");
        QCOMPARE(
            files.replaceInStrings("maps/xx-one/2026110101-car/", ""),
            (QStringList{"manifest.json", "manifest.json.sig", "routing.tar", "search.sqlite", "tiles.pmtiles"}));
    }

    void refusesWrongFiles_data() {
        QTest::addColumn<QByteArray>("data");
        QTest::addColumn<int>("failure");
        const auto add = [](const char *name, const QByteArray &data, MapFailure failure = MapFailure::DamagedFile) {
            QTest::newRow(name) << data << int(failure);
        };
        const Package map = package();
        const std::vector<TarEntry> good = waypack(map, &m_navit);
        add("good", tar(good), MapFailure::None);
        add("empty", {});
        add("short", "waypack");
        add("something else", QByteArray(100'000, 'x'));
        add("only zeros", QByteArray(100'000, 0));
        add("no manifest", tar({good.begin() + 1, good.end()}));
        add("no tiles", tar({good.begin(), good.begin() + 2}));
        std::vector<TarEntry> entries = good;
        entries.push_back(good.front());
        add("two manifests", tar(entries));
        entries = good;
        entries[1].data.chop(1);
        add("short signature", tar(entries));
        entries[1].data = good[1].data + good[1].data;
        add("long signature", tar(entries));
        entries = good;
        entries[2].data += 'x';
        add("another size", tar(entries));
        entries = good;
        entries[0].data = "{";
        add("no JSON", tar(entries), MapFailure::NotUsable);
        entries[0].data = QByteArray(1'000'001, ' ');
        add("large manifest", tar(entries));
        entries = std::vector<TarEntry>(200, {"notes.txt", "x"});
        entries.insert(entries.end(), good.begin(), good.end());
        add("many files", tar(entries));
        Package other = map;
        other.folder.set("min_navit", "99.0.0");
        add("later Navit", tar(waypack(other, &m_navit)), MapFailure::NotUsable);
        other = map;
        other.folder.set("region", "con");
        add("name of a device", tar(waypack(other, &m_navit)));
        /* the size of the first file */
        for (const char *size :
             {"77777777777", "-0000000001", "00000000009", "           ", "\x80\x01\x02\x03\x04\x05"}) {
            QByteArray data = tar(good);
            data.replace(124, qstrlen(size), size);
            qint64 sum = 8 * ' ';
            for (int i = 0; i < 512; i++) sum += i >= 148 && i < 156 ? 0 : static_cast<unsigned char>(data[i]);
            data.replace(148, 6, QByteArray::number(sum, 8).rightJustified(6, '0'));
            add(QByteArray("size ") + QByteArray(size).toHex(), data);
        }
    }
    void refusesWrongFiles() {
        QFETCH(const QByteArray, data);
        QFETCH(const int, failure);
        const MapFile found = describe_map_file(write(data), reader());
        QVERIFY2(int(found.problem.failure) == failure, qPrintable(found.problem.text()));
        QCOMPARE(found.problem.text().isEmpty(), failure == int(MapFailure::None));
    }

    /** Like after a copy that was interrupted. The region is still known if its description is there. */
    void refusesAFileThatIsCutOff() {
        const Package map = package();
        const std::vector<TarEntry> entries = waypack(map, &m_navit);
        const QByteArray whole = tar(entries);
        /* one empty block shows that this is the end */
        const qint64 needed = whole.size() - 512;
        for (qint64 size = 0; size < whole.size(); size += size < 3000 ? 97 : 1013) {
            const MapFile found = describe_map_file(write(whole.first(size)), reader());
            const MapFailure expected = size < needed ? MapFailure::DamagedFile : MapFailure::None;
            QVERIFY2(found.problem.failure == expected, QByteArray::number(size));
            if (size > 512 + map.manifest().size() + 512) QCOMPARE(found.region.id, "xx-one");
        }
    }

    /** It is always refused or read, and nothing else happens */
    void survivesRandomDamage() {
        const Package map = package();
        const QByteArray whole = tar(waypack(map, &m_other, false));
        QRandomGenerator random(1);
        for (int i = 0; i < 500; i++) {
            QByteArray data = whole;
            const int bytes = random.bounded(1, 20);
            for (int j = 0; j < bytes; j++) {
                /* most of them where the names and sizes are */
                const qsizetype at = random.bounded(3) ? random.bounded(3000) : random.bounded(int(data.size()));
                data[at] = static_cast<char>(random.bounded(256));
            }
            const WaypackFile file(write(data));
            for (const char *name : {"manifest.json", "manifest.json.sig", "tiles.pmtiles", "routing-car.tar.zst"}) {
                if (const WaypackFile::Entry *entry = file.find(name))
                    QVERIFY(entry->position >= 512 && entry->position + entry->size <= data.size());
            }
            describe_map_file(file.path(), reader());
        }
    }

    /** The address of a wanted map is in a file of the folder for maps, and that can be a card of somebody else */
    void leadsToNoOtherComputer() {
        const QString path = write("x");
        QCOMPARE(WaypackFile::pathOf(WaypackFile::addressOf(path, "tiles.pmtiles")), path);
        QCOMPARE(WaypackFile::addressOf(path, "tiles.pmtiles").fragment(), "tiles.pmtiles");
        const QString strange = m_stick + "/50% #1 \xC3\xA4?.waypack";
        QCOMPARE(
            WaypackFile::pathOf(QUrl(WaypackFile::addressOf(strange).toString(QUrl::FullyEncoded), QUrl::StrictMode)),
            strange);
        for (const char *address :
             {"file://server/share/one.waypack", "file:////server/share/one.waypack", "https://example.org/one.waypack",
              "file:one.waypack", "", "file:///", "one.waypack"})
            QVERIFY2(WaypackFile::pathOf(QUrl(address)).isEmpty(), address);
#ifdef Q_OS_WIN
        /* elsewhere this is only a strange name on this device */
        QVERIFY(WaypackFile::pathOf(QUrl("file:///%5C%5Cserver/one.waypack")).isEmpty());
#endif
    }

#pragma endregion
#pragma region Looking

    void findsFilesAtTheirPlaces() {
        const QByteArray one = tar(waypack(package(), &m_navit)), two = tar(waypack(package("xx-two"), &m_navit));
        const QStringList expected{
            write(one, "one.waypack"), write(one, "UPPER.WAYPACK"), write(two, "maps/two.waypack")};
        write(one, "._one.waypack");
        write(one, "other/one.waypack");
        write(one, "maps/deeper/one.waypack");
        write(one, "one.waypack.txt");
        QVERIFY(QDir().mkpath(m_stick + "/folder.waypack"));
        const QString other = m_dir->filePath("other");
        QVERIFY(QDir().mkpath(other));
        const std::vector<StorageDrive> drives{
            {.folder = other, .name = "EMPTY"},
            {.folder = m_stick, .name = "STICK"},
            {.folder = m_dir->filePath("no")}};
        const std::vector<MapFile> found = find_map_files(drives, reader(), false);
        QStringList paths;
        for (const MapFile &file : found) {
            paths << file.path;
            QCOMPARE(file.drive, "STICK");
            QCOMPARE(file.problem, MapProblem());
        }
        paths.sort();
        QStringList sorted = expected;
        sorted.sort();
        QCOMPARE(paths, sorted);
        QVERIFY(find_map_files(drives, reader(), true).empty());
    }

    /** A disk of the network that is gone would stop everything that asks it for anything */
    void knowsTheDrivesOfLinux() {
        const QByteArray mounts =
            "sysfs /sys sysfs rw,nosuid 0 0\n"
            "/dev/nvme0n1p2 / ext4 rw,relatime 0 0\n"
            "/dev/nvme0n1p1 /boot/efi vfat rw 0 0\n"
            "/dev/sda1 /media/user/MY\\040STICK vfat rw 0 0\n"
            "server:/maps /mnt/server nfs4 rw 0 0\n"
            "//server/share /media/share cifs rw 0 0\n"
            "systemd-1 /mnt/card autofs rw 0 0\n"
            "/dev/mmcblk0p1 /mnt/card exfat rw 0 0\n"
            "/dev/sdb1 /run/media/user/K\xC3\xA4rtchen ext4 rw 0 0\n"
            "/dev/fuse /storage/emulated fuse rw 0 0\n"
            "/dev/fuse /storage/1234-ABCD fuse rw 0 0\n"
            "/dev/sdc1 /media/hidden vfat rw 0 0\n"
            "server:/maps /media/hidden nfs rw 0 0\n"
            "broken\n";
        QCOMPARE(
            mounted_drives(mounts), QStringList(
                                        {"/media/user/MY STICK", "/mnt/card",
                                         QString::fromUtf8("/run/media/user/K\xC3\xA4rtchen"), "/storage/1234-ABCD"}));
    }

    /** Without a tap it only looks when there is another drive, so that a disk can sleep */
    void looksOnlyWhenItHasAReason() {
        write(tar(waypack(package(), &m_navit)));
        bool has_stick = false;
        std::atomic<int> looks = 0;
        MapManagerOptions options = options_for_drive(m_stick);
        options.drives = [&, real = options.drives] {
            looks++;
            return has_stick ? real() : std::vector<StorageDrive>();
        };
        const std::unique_ptr<Program> program = start(options);
        QVERIFY(program);
        MapManager &manager = *program->manager;
        QVERIFY(manager.files().empty());
        QSignalSpy changed(&manager, &MapManager::filesChanged);
        /* twice, so that the answer of the first one was used */
        const auto lookQuickly = [&] {
            const int before = looks;
            return QTest::qWaitFor([&] { return manager.lookForFiles(false), looks > before + 1; }, long_time);
        };
        QVERIFY(lookQuickly());
        has_stick = true;
        QTRY_VERIFY_WITH_TIMEOUT((manager.lookForFiles(false), manager.files().size() == 1), long_time);
        QCOMPARE(changed.size(), 1);
        QVERIFY(write(tar(waypack(package("xx-two"), &m_navit)), "two.waypack").size());
        QVERIFY(lookQuickly());
        QCOMPARE(manager.files().size(), std::size_t(1));
        /* both at the same time */
        manager.lookForFiles(false);
        manager.lookForFiles(true);
        manager.lookForFiles(true);
        QTRY_COMPARE_WITH_TIMEOUT(manager.files().size(), std::size_t(2), long_time);
        QVERIFY(!manager.isLookingForFiles());
        has_stick = false;
        QTRY_VERIFY_WITH_TIMEOUT((manager.lookForFiles(false), manager.files().empty()), long_time);
    }

    /** A disk that hangs doesn't stop anything else */
    void goesOnWhileADiskHangs() {
        QSemaphore hangs;
        std::atomic<bool> is_waiting = false;
        const QString path = write(tar(waypack(package(), &m_navit)));
        MapManagerOptions options = options_for_drive(m_stick);
        options.drives = [&, real = options.drives] {
            if (is_waiting) hangs.acquire();
            return real();
        };
        const std::unique_ptr<Program> program = start(options);
        QVERIFY(program);
        is_waiting = true;
        program->manager->lookForFiles(true);
        QVERIFY(program->manager->installFile(path));
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state()), int(MapState::Installed), long_time);
        QVERIFY(program->manager->isLookingForFiles());
        is_waiting = false;
        hangs.release(10);
    }

    /** Not even the end of the program */
    void endsWhileADiskHangs() {
        struct Disk {
            QSemaphore hangs, has_answered;
            std::atomic<bool> is_waiting = false;
        };
        /* it is still used when the program is gone */
        const auto disk = std::make_shared<Disk>();
        MapManagerOptions options = options_for_drive(m_stick);
        options.drives = [disk, real = options.drives] {
            if (disk->is_waiting) {
                disk->hangs.acquire();
                disk->has_answered.release();
            }
            return real();
        };
        std::unique_ptr<Program> program = start(options);
        QVERIFY(program);
        disk->is_waiting = true;
        program->manager->lookForFiles(false);
        QSemaphore has_ended;
        std::atomic<bool> has_waited = false;
        const std::unique_ptr<QThread> helper(QThread::create([&] {
            has_waited = !has_ended.tryAcquire(1, long_time);
            disk->hangs.release(10);
        }));
        helper->start();
        program.reset();
        has_ended.release();
        QVERIFY(helper->wait());
        QVERIFY(!has_waited);
        QVERIFY(disk->has_answered.tryAcquire(1, long_time));
    }

#pragma endregion
#pragma region Installing

    /** With the same question as for a server, and only once */
    void installsAndUpdates() {
        Package map = package("xx-one", first_build, "Old");
        const QString first = write(tar(waypack(map, &m_other, false)), "first.waypack");
        std::unique_ptr<Program> program = start();
        QVERIFY(program);
        MapManager &manager = *program->manager;
        QCOMPARE(manager.files().size(), std::size_t(1));
        QCOMPARE(manager.useOf(manager.files()[0]), MapFileUse::New);
        QVERIFY(!manager.installFile(m_stick + "/other.waypack"));
        QSignalSpy asked(&manager, &MapManager::questionAsked), installed(&manager, &MapManager::installed);
        QVERIFY(manager.installFile(first));
        QTRY_COMPARE_WITH_TIMEOUT(asked.size(), 1, long_time);
        QCOMPARE(int(program->state()), int(MapState::Asking));
        QVERIFY(manager.question("xx-one")->is_file && !manager.question("xx-one")->was_other);
        QCOMPARE(manager.question("xx-one")->key, m_other.open.toHex());
        QCOMPARE(manager.useOf(manager.files()[0]), MapFileUse::Running);
        /* nothing but the manifest is there before the answer */
        QCOMPARE(
            all("maps/xx-one"),
            (QStringList{
                "maps/xx-one", "maps/xx-one/2026110101-car.part", "maps/xx-one/2026110101-car.part/manifest.json"}));
        manager.answer("xx-one", true);
        QTRY_COMPARE_WITH_TIMEOUT(installed.size(), 1, long_time);
        QCOMPARE(int(program->state()), int(MapState::Installed));
        QVERIFY(program->region().is_foreign && !program->region().is_from_file);
        QCOMPARE(manager.useOf(manager.files()[0]), MapFileUse::Installed);
        QVERIFY(!manager.installFile(first));

        map.folder.set("build", second_build);
        const QString second = write(tar(waypack(map, &m_other, false)), "second.waypack");
        QVERIFY(look(manager));
        QCOMPARE(manager.useOf(manager.files()[1]), MapFileUse::Update);
        install(*program, second);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(asked.size(), 1);
        QCOMPARE(program->region().installed_build, second_build);
        QCOMPARE(manager.useOf(manager.files()[0]), MapFileUse::Older);
        QVERIFY(!manager.installFile(first));

        /* somebody else is another question */
        map.folder.set("build", second_build + 1);
        QVERIFY(!write(tar(waypack(map, nullptr)), "third.waypack").isEmpty());
        QVERIFY(look(manager));
        QVERIFY(manager.installFile(m_stick + "/third.waypack"));
        QTRY_COMPARE_WITH_TIMEOUT(asked.size(), 2, long_time);
        QVERIFY(manager.question("xx-one")->was_other && manager.question("xx-one")->key.isEmpty());
        manager.answer("xx-one", false);
        QTRY_COMPARE_WITH_TIMEOUT(all("maps/xx-one/2026120102").size(), 0, long_time);
        QCOMPARE(int(program->state()), int(MapState::Installed));
        QCOMPARE(program->region().installed_build, second_build);
    }

    /** The key of a maker is public, so it says nothing without a signature */
    void asksAgainWithoutASignature() {
        std::vector<TarEntry> damaged = waypack(package(), &m_other, false),
                              unsigned_one = waypack(package("xx-one", second_build, "New"), &m_other, false);
        for (TarEntry &entry : damaged) {
            if (entry.name == "tiles.pmtiles") entry.data.back() = static_cast<char>(entry.data.back() ^ 1);
        }
        std::erase_if(unsigned_one, [](const TarEntry &entry) { return entry.name == "manifest.json.sig"; });
        const QString first = write(tar(damaged), "first.waypack"), second = write(tar(unsigned_one), "second.waypack");
        const std::unique_ptr<Program> program = start();
        QVERIFY(program);
        MapManager &manager = *program->manager;
        QVERIFY(manager.installFile(first));
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state()), int(MapState::Asking), long_time);
        manager.answer("xx-one", true);
        QTRY_COMPARE_WITH_TIMEOUT(int(program->failure()), int(MapFailure::DamagedFile), long_time);
        QVERIFY(manager.installFile(second));
        QTRY_VERIFY_WITH_TIMEOUT(
            program->state() == MapState::Asking || program->state() == MapState::Installed, long_time);
        QCOMPARE(int(program->state()), int(MapState::Asking));
        QVERIFY(manager.question("xx-one")->key.isEmpty());
    }

    /** What is wrong is only known when it is read. The map from before stays. */
    void refusesWrongContent_data() {
        QTest::addColumn<int>("kind");
        QTest::addColumn<int>("failure");
        QTest::newRow("signature of somebody else") << 0 << int(MapFailure::WrongSignature);
        QTest::newRow("damaged tiles") << 1 << int(MapFailure::DamagedFile);
        QTest::newRow("damaged routes") << 2 << int(MapFailure::DamagedFile);
        QTest::newRow("unpacks to more") << 3 << int(MapFailure::DamagedFile);
    }
    void refusesWrongContent() {
        QFETCH(const int, kind);
        QFETCH(const int, failure);
        const QString first = write(tar(waypack(package("xx-one", first_build, "Old"), &m_navit)), "first.waypack");
        const std::unique_ptr<Program> program = start();
        QVERIFY(program);
        install(*program, first);
        if (QTest::currentTestFailed()) return;
        const QStringList before = all("maps/xx-one");

        Package map = package("xx-one", second_build, "New");
        /* what is the same as in the installed map isn't read again */
        map.folder.routing.append("other routes");
        map.pack();
        if (kind == 3) {
            QByteArray &packed = map.files.back().second;
            packed = compress(QByteArray(30'000'000, 0));
            map.folder.set("parts.2.download.size", packed.size());
            map.folder.set("parts.2.download.sha256", QString::fromLatin1(sha256(packed)));
        }
        std::vector<TarEntry> entries = waypack(map, &m_navit);
        if (kind == 0) entries[1].data = m_other.sign(map.manifest());
        if (kind == 1) entries[2].data[entries[2].data.size() / 2] ^= 1;
        if (kind == 2) entries[4].data[entries[4].data.size() / 2] ^= 1;
        const QString second = write(tar(entries), "second.waypack");
        QVERIFY(look(*program->manager));
        QVERIFY(program->manager->installFile(second));
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state()), int(MapState::Failed), long_time);
        QVERIFY2(int(program->failure()) == failure, qPrintable(program->region().problem.text()));
        QCOMPARE(program->region().installed_build, first_build);
        QCOMPARE(program->used(), QStringList());
        program->manager->cancel("xx-one");
        QTRY_COMPARE_WITH_TIMEOUT(all("maps/xx-one"), before, long_time);
    }

    /** At each part that is read. Then it goes on with what is there, also if the stick has another letter now. */
    void survivesAStickThatIsPulledOut() {
        const Package map = largePackage(second_build);
        const QByteArray data = tar(waypack(map, &m_navit));
        const QString first = write(tar(waypack(package("xx-one", first_build), &m_navit)), "first.waypack");
        const QString second = write(data, "second.waypack");
        std::atomic<int> reads = 0, reads_left = -1;
        MapManagerOptions options = options_for_drive(m_dir->filePath("drives"));
        QString stick = m_stick;
        options.drives = [&stick] { return std::vector<StorageDrive>{{.folder = stick, .name = stick, .size = 1}}; };
        options.store.flush_size = 1;
        options.store.before_read = [&] {
            reads++;
            if (reads_left == 0) return false;
            if (reads_left > 0) reads_left--;
            return true;
        };
        std::unique_ptr<Program> program = start(options);
        QVERIFY(program);
        install(*program, first);
        if (QTest::currentTestFailed()) return;
        reads = 0;
        for (int i = 0;; i++) {
            QVERIFY(i < 50);
            reads_left = i;
            const bool begins = i == 0;
            if (begins)
                QVERIFY(program->manager->installFile(second));
            else {
                program->manager->cancel("xx-one");
                QTRY_COMPARE_WITH_TIMEOUT(all("maps/xx-one/2026120101").size(), 0, long_time);
                QVERIFY(program->manager->installFile(stick + "/second.waypack"));
            }
            QTRY_VERIFY_WITH_TIMEOUT(
                program->state() == MapState::Failed ||
                    (program->state() == MapState::Installed && !program->region().is_wanted),
                long_time);
            if (program->state() == MapState::Installed) break;
            QCOMPARE(int(program->failure()), int(MapFailure::NoFile));
            QCOMPARE(program->region().installed_build, first_build);
            QVERIFY(program->region().is_from_file);
        }
        QVERIFY(reads > 10);
        QCOMPARE(program->region().installed_build, second_build);
        QVERIFY(program->manager->remove("xx-one"));
        QTRY_COMPARE_WITH_TIMEOUT(all("maps/xx-one").size(), 0, long_time);

        /* the last block of the routes is missing */
        const int whole = [&] {
            reads_left = -1;
            reads = 0;
            install(*program, second);
            return int(reads);
        }();
        if (QTest::currentTestFailed()) return;
        QVERIFY(program->manager->remove("xx-one"));
        QTRY_COMPARE_WITH_TIMEOUT(all("maps/xx-one").size(), 0, long_time);
        reads_left = whole - 1;
        QVERIFY(program->manager->installFile(second));
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state()), int(MapState::Failed), long_time);
        QCOMPARE(int(program->failure()), int(MapFailure::NoFile));
        /* another start of the program, without the stick */
        stick = m_dir->filePath("other");
        program.reset();
        program = start(options);
        QVERIFY(program);
        QCOMPARE(int(program->state()), int(MapState::Failed));
        reads_left = -1;
        QVERIFY(QFile::rename(second, m_dir->filePath("hidden")));
        program->manager->resume("xx-one");
        QTRY_VERIFY_WITH_TIMEOUT(program->state() == MapState::Failed, long_time);
        QCOMPARE(int(program->failure()), int(MapFailure::NoFile));
        QVERIFY(QDir().mkpath(stick) && QFile::rename(m_dir->filePath("hidden"), stick + "/again.waypack"));
        QVERIFY(look(*program->manager));
        reads = 0;
        program->manager->resume("xx-one");
        QTRY_VERIFY_WITH_TIMEOUT(program->state() == MapState::Installed && !program->region().is_wanted, long_time);
        /* everything else was there already */
        QCOMPARE(int(reads), 1);
    }

    /** What is left of an earlier try can be damaged by a power loss */
    void beginsAgainWithDamagedParts() {
        const QString path = write(tar(waypack(largePackage(), &m_navit)));
        int reads_left = 4;
        MapManagerOptions options = options_for_drive(m_stick);
        options.store.before_read = [&] { return reads_left < 0 || reads_left-- > 0; };
        const std::unique_ptr<Program> program = start(options);
        QVERIFY(program && program->manager->installFile(path));
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state()), int(MapState::Failed), long_time);
        QStringList partial = all("maps/xx-one");
        partial.removeIf([](const QString &name) { return !name.endsWith(".partial"); });
        QCOMPARE(partial.size(), 1);
        QFile file(m_dir->filePath(partial[0]));
        QVERIFY(file.open(QIODevice::ReadWrite) && file.size() > 100);
        file.seek(50);
        file.write("damaged");
        file.close();
        reads_left = -1;
        program->manager->resume("xx-one");
        QTRY_VERIFY2_WITH_TIMEOUT(
            program->state() == MapState::Installed, qPrintable(program->region().problem.text()), long_time);
    }

    void canBePausedAndCancelled() {
        const QString path = write(tar(waypack(largePackage(), &m_navit)));
        QSemaphore goes_on;
        std::atomic<int> reads = 0;
        std::atomic<bool> waits = true;
        MapManagerOptions options = options_for_drive(m_stick);
        options.store.before_read = [&] {
            if (++reads == 5 && waits) goes_on.acquire();
            return true;
        };
        const std::unique_ptr<Program> program = start(options);
        QVERIFY(program);
        MapManager &manager = *program->manager;
        QVERIFY(manager.installFile(path));
        QTRY_VERIFY_WITH_TIMEOUT(reads == 5, long_time);
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state()), int(MapState::Downloading), long_time);
        QVERIFY(program->region().is_from_file);
        QVERIFY(program->region().done > 0 && program->region().done < program->region().total);
        manager.pause("xx-one");
        QCOMPARE(int(program->state()), int(MapState::Paused));
        goes_on.release();
        QTest::qWait(50);
        QCOMPARE(int(program->state()), int(MapState::Paused));
        manager.resume("xx-one");
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state()), int(MapState::Installed), long_time);
        QVERIFY(manager.remove("xx-one"));
        QTRY_COMPARE_WITH_TIMEOUT(all("maps/xx-one").size(), 0, long_time);

        reads = 0;
        QVERIFY(manager.installFile(path));
        QTRY_VERIFY_WITH_TIMEOUT(reads == 5, long_time);
        manager.cancel("xx-one");
        goes_on.release();
        QTRY_COMPARE_WITH_TIMEOUT(all("maps/xx-one").size(), 0, long_time);
        QCOMPARE(int(program->state()), int(MapState::Available));
    }

    /** The server and the stick have different builds */
    void keepsServerAndFilesApart() {
        Server server;
        server.publish(package("xx-one", second_build, "Server"));
        const QString path = write(tar(waypack(package("xx-one", first_build, "Stick"), &m_navit)));
        bool is_there = false;
        MapManagerOptions options = options_for_drive(m_stick);
        options.catalog = server.address();
        options.store.before_read = [&] { return is_there; };
        const std::unique_ptr<Program> program = start(options);
        QVERIFY(program);
        MapManager &manager = *program->manager;
        manager.loadCatalog();
        QTRY_VERIFY_WITH_TIMEOUT(manager.catalog(), long_time);
        server.http.requests.clear();
        QVERIFY(manager.installFile(path));
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state()), int(MapState::Failed), long_time);
        QCOMPARE(program->region().new_download, 0);
        /* trying again doesn't download the newer one */
        is_there = true;
        manager.resume("xx-one");
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state()), int(MapState::UpdateAvailable), long_time);
        QVERIFY(server.http.requests.isEmpty());
        QCOMPARE(program->region().installed_build, first_build);
        QVERIFY(manager.install("xx-one"));
        QTRY_COMPARE_WITH_TIMEOUT(program->region().installed_build, second_build, long_time);
        QCOMPARE(manager.useOf(manager.files()[0]), MapFileUse::Older);
    }

    void doesNotReplaceAMapThatHasMore() {
        const QString first = write(tar(waypack(package(), &m_navit)), "first.waypack");
        Package map = package("xx-one", second_build);
        map.files.pop_back();
        const QString second = write(tar(waypack(map, &m_navit)), "second.waypack");
        const std::unique_ptr<Program> program = start();
        QVERIFY(program);
        MapManager &manager = *program->manager;
        QCOMPARE(manager.useOf(manager.files()[1]), MapFileUse::New);
        install(*program, first);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(int(manager.problemOf(manager.files()[1]).failure), int(MapFailure::LessThanNow));
        QVERIFY(!manager.installFile(second));
    }

    /** The file is on a stick with enough space, but the device is full */
    void saysWhatIsMissing() {
        const QString path = write(tar(waypack(largePackage(), &m_navit)));
        MapManagerOptions options = options_for_drive(m_stick);
        options.store.free_space = [] { return qint64(1'000'000); };
        const std::unique_ptr<Program> program = start(options);
        QVERIFY(program && program->manager->installFile(path));
        QTRY_COMPARE_WITH_TIMEOUT(int(program->state()), int(MapState::Failed), long_time);
        QCOMPARE(int(program->failure()), int(MapFailure::NoSpace));
        QVERIFY(program->region().problem.missing > 0);
    }

#pragma endregion
};

QTEST_GUILESS_MAIN(TestMapFile)

#include "testMapFile.moc"
