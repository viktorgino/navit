#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <atomic>
#include <thread>

#include "core/bookmarks_import.h"
#include "core/bookmarks_store.h"
#include "core/coordinates.h"
#include "map_fixture.h"
#include "sanitizers.h"

static const SavedPlace zoo{"Zoo", {52.508, 13.337}};
static const SavedPlace park{"Park \"am See\" \u00e4\u00f6", {-33.9, 151.2}};
static const SavedPlace harbour{"Harbour", {53.54, 9.98}};

static QStringList labels(const QList<SavedPlace> &places) {
    QStringList ret;
    for (const SavedPlace &place : places) ret << place.label;
    return ret;
}

class TestBookmarks : public QObject {
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    QString m_file;

    void write(const QString &path, const QByteArray &data) {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(data), data.size());
    }
    QByteArray read(const QString &path) {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }

   private slots:
    void initTestCase() {
        QVERIFY(MapFixture::init());
        QStandardPaths::setTestModeEnabled(true);
    }
    void init() {
        m_dir = std::make_unique<QTemporaryDir>();
        QVERIFY(m_dir->isValid());
        /* the folder is created if it is needed */
        m_file = m_dir->filePath("some/folder/bookmarks.json");
    }

    void startsEmpty() {
        const BookmarksStore store(m_file);
        QVERIFY(store.isNew());
        QVERIFY(store.favourites().isEmpty());
        QVERIFY(store.recents().isEmpty());
        QVERIFY(!store.home() && !store.work() && !store.destination() && !store.center());
        QVERIFY(!QFile::exists(m_file));
    }

    void keepsEverything() {
        {
            BookmarksStore store(m_file);
            store.addFavourite(zoo);
            store.addFavourite(park);
            store.setHome(harbour);
            store.setWork(zoo);
            store.addRecent(harbour);
            store.setDestination(SavedDestination{{zoo, park}});
            store.setCenter({1.25, -2.5});
            QVERIFY(!store.routeOptions());
            store.setRouteOptions({RoadKind::Ferry | RoadKind::Toll});
            QVERIFY(!store.isVoiceMuted());
            store.setVoiceMuted(true);
            QVERIFY(!store.showBuildings());
            store.setShowBuildings(false);
            QVERIFY(store.mapDetails().isEmpty());
            store.setMapDetails("less");
            QVERIFY(!store.alertSettings());
            store.setAlertSettings({.sharpBends = false, .speedCameras = true});
        }
        const BookmarksStore store(m_file);
        QVERIFY(!store.isNew());
        QCOMPARE(labels(store.favourites()), (QStringList{zoo.label, park.label}));
        QVERIFY(store.favourites()[1].geo == park.geo);
        QCOMPARE(store.home()->label, harbour.label);
        QCOMPARE(store.work()->label, zoo.label);
        QCOMPARE(labels(store.recents()), QStringList{harbour.label});
        QCOMPARE(labels(store.destination()->waypoints), (QStringList{zoo.label, park.label}));
        QVERIFY(store.destination()->waypoints[0].geo == zoo.geo);
        QVERIFY(store.destination()->waypoints[1].geo == park.geo);
        QVERIFY(store.center() == (GeoCoord{1.25, -2.5}));
        QCOMPARE(store.routeOptions(), RouteOptions{RoadKind::Ferry | RoadKind::Toll});
        QVERIFY(store.isVoiceMuted());
        QVERIFY((store.alertSettings() == AlertSettings{.sharpBends = false, .speedCameras = true}));
        QVERIFY(store.showBuildings() == false);
        QCOMPARE(store.mapDetails(), "less");
    }

    /** The places of a file are in a folder of their own. If it is opened twice they are only there once. */
    void folders() {
        const QString folder = "Walk <1>";
        {
            BookmarksStore store(m_file);
            QSignalSpy changed(&store, &BookmarksStore::bookmarksChanged);
            QVERIFY(store.addFavourite(zoo));
            QCOMPARE(store.addFavourites({harbour, zoo, park, harbour}, folder), 2);
            QCOMPARE(changed.count(), 2);
            QCOMPARE(store.addFavourites({park, harbour}, folder), 0);
            QCOMPARE(store.addFavourites({park}, "Another"), 0);
            QCOMPARE(store.addFavourites({}, folder), 0);
            QCOMPARE(changed.count(), 2);
            /* the same name somewhere else is another place */
            QCOMPARE(store.addFavourites({{park.label, {1, 2}}}, "Another"), 1);
            QCOMPARE(store.addFavourites({{"Last", {1, 2}}}, folder), 1);
            QVERIFY(store.addFavourite({"Own", {3, 4}}));
        }
        BookmarksStore store(m_file);
        QCOMPARE(labels(store.favourites()), (QStringList{"Zoo", "Own", "Harbour", park.label, "Last", park.label}));
        QStringList folders;
        for (const SavedPlace &place : store.favourites()) folders << place.folder;
        QCOMPARE(folders, (QStringList{"", "", folder, folder, folder, "Another"}));
        QCOMPARE(store.removeFolder(""), 0);
        QCOMPARE(store.removeFolder("Unknown"), 0);
        QCOMPARE(store.removeFolder(folder), 3);
        QCOMPARE(labels(BookmarksStore(m_file).favourites()), (QStringList{"Zoo", "Own", park.label}));
        QCOMPARE(store.addFavourites({harbour}, folder), 1);
    }

    /** Thousands of places of a file don't make the program wait */
    void largeFolder() {
        QList<SavedPlace> places;
        for (int i = 0; i < 20000; i++) places << SavedPlace{QString::number(i / 2), {i % 2 ? 1. : 2., i / 1000.}};
        BookmarksStore store(m_file);
        QElapsedTimer timer;
        timer.start();
        QCOMPARE(store.addFavourites(places, "Many"), 20000);
        QCOMPARE(store.addFavourites(places, "Many"), 0);
        QVERIFY2(timer.elapsed() < 5000 * slower, qPrintable(QString::number(timer.elapsed())));
        QCOMPARE(BookmarksStore(m_file).favourites().size(), 20000);
    }

    /** The way that the user follows is still there after a restart, and an old or damaged file is no problem */
    void ways() {
        {
            BookmarksStore store(m_file);
            store.setDestination(SavedDestination{
                {zoo, park}, {{.waypoint = 1, .line = {zoo.geo, harbour.geo, park.geo}, .done = 1234.5}}});
        }
        const BookmarksStore store(m_file);
        QCOMPARE(store.destination()->ways.size(), 1);
        const SavedWay way = store.destination()->ways[0];
        QCOMPARE(way.waypoint, 1);
        QCOMPARE(way.done, 1234.5);
        QCOMPARE(way.line, (QList<GeoCoord>{zoo.geo, harbour.geo, park.geo}));

        write(
            m_file,
            "{\"destination\": {\"waypoints\": [{\"lat\": 1, \"lng\": 2, \"label\": \"A\"}], \"ways\": ["
            "{\"waypoint\": 0, \"line\": [1, 2, 3]}, {\"waypoint\": -3, \"line\": []}, {\"line\": [1, 2]}, 7, "
            "{\"waypoint\": 0, \"line\": [1, 200]}, {\"waypoint\": 0, \"line\": [\"x\", 1]}]}}");
        const BookmarksStore damaged(m_file);
        QCOMPARE(labels(damaged.destination()->waypoints), QStringList{"A"});
        QCOMPARE(damaged.destination()->ways.size(), 1);
        QCOMPARE(damaged.destination()->ways[0].line, (QList<GeoCoord>{{1, 2}}));
    }

    void showsBuildingsAgain() {
        BookmarksStore(m_file).setShowBuildings(false);
        BookmarksStore(m_file).setShowBuildings(true);
        QVERIFY(BookmarksStore(m_file).showBuildings() == true);
    }

    void switchesTheVoiceOnAgain() {
        BookmarksStore(m_file).setVoiceMuted(true);
        BookmarksStore(m_file).setVoiceMuted(false);
        QVERIFY(!BookmarksStore(m_file).isVoiceMuted());
    }

    /** Nothing is to be avoided, that isn't the same as nothing was chosen */
    /** What is missing in the file is as if nobody had changed it, and nobody gets the cameras because of a mistake */
    void readsPartsOfTheAlertSettings() {
        QVERIFY(QDir().mkpath(QFileInfo(m_file).path()));
        write(m_file, R"({"version":1,"alerts":{"voice":false,"schools":"no","speed_cameras":1}})");
        QVERIFY((BookmarksStore(m_file).alertSettings() == AlertSettings{.voice = false}));
        write(m_file, R"({"version":1,"alerts":true})");
        QVERIFY(!BookmarksStore(m_file).alertSettings());
    }

    void keepsEmptyRouteOptions() {
        BookmarksStore(m_file).setRouteOptions({});
        QCOMPARE(BookmarksStore(m_file).routeOptions(), RouteOptions());
    }

    void changesFavourites() {
        BookmarksStore store(m_file);
        QSignalSpy changed(&store, &BookmarksStore::bookmarksChanged);
        QVERIFY(changed.isValid());
        QVERIFY(store.addFavourite(zoo));
        QVERIFY(store.addFavourite(park));
        QVERIFY(store.addFavourite(harbour));
        QVERIFY(!store.addFavourite(park));
        QCOMPARE(changed.size(), 3);

        QVERIFY(store.moveFavourite(2, 0));
        QVERIFY(store.renameFavourite(1, "Animals"));
        QCOMPARE(labels(store.favourites()), (QStringList{"Harbour", "Animals", park.label}));
        QVERIFY(store.removeFavourite(0));
        QCOMPARE(labels(store.favourites()), (QStringList{"Animals", park.label}));
        QCOMPARE(changed.size(), 6);

        for (int index : {-1, 2}) {
            QVERIFY(!store.removeFavourite(index));
            QVERIFY(!store.renameFavourite(index, "x"));
            QVERIFY(!store.moveFavourite(index, 0));
            QVERIFY(!store.moveFavourite(0, index));
        }
        QCOMPARE(changed.size(), 6);
        QCOMPARE(labels(BookmarksStore(m_file).favourites()), (QStringList{"Animals", park.label}));

        store.setHome(zoo);
        store.setHome(std::nullopt);
        QCOMPARE(changed.size(), 8);
        QVERIFY(!BookmarksStore(m_file).home());
    }

    void changesRecents() {
        BookmarksStore store(m_file);
        QSignalSpy changed(&store, &BookmarksStore::recentsChanged);
        store.setRecentsLimit(3);
        store.addRecent(zoo);
        store.addRecent(park);
        store.addRecent(zoo);
        QCOMPARE(labels(store.recents()), (QStringList{"Zoo", park.label}));
        /* the name of a known place is used */
        store.addRecent({"", park.geo});
        QCOMPARE(labels(store.recents()), (QStringList{park.label, "Zoo"}));
        store.addRecent({"", {10, 20}});
        QVERIFY(!store.recents().first().label.isEmpty());
        QCOMPARE(changed.size(), 5);

        for (int i = 0; i < 10; i++) store.addRecent({QString::number(i), {i + 0.5, 0}});
        QCOMPARE(labels(store.recents()), (QStringList{"9", "8", "7"}));
        QVERIFY(store.removeRecent(1));
        QVERIFY(!store.removeRecent(2));
        QCOMPARE(labels(BookmarksStore(m_file).recents()), (QStringList{"9", "7"}));
        store.clearRecents();
        QVERIFY(BookmarksStore(m_file).recents().isEmpty());
    }

    void removesDestination() {
        BookmarksStore store(m_file);
        store.setDestination(std::nullopt);
        QVERIFY(!QFile::exists(m_file));
        store.setDestination(SavedDestination{{zoo}});
        QVERIFY(BookmarksStore(m_file).destination());
        store.setDestination(SavedDestination{});
        QVERIFY(!BookmarksStore(m_file).destination());
    }

    /** A file of an older version has only one name for all stops */
    void readsDestinationWithOneName() {
        QVERIFY(QDir().mkpath(QFileInfo(m_file).path()));
        write(
            m_file, R"({"destination": {"waypoints": [{"lat": 1, "lng": 2}, {"lat": 3, "lng": 4}], "label": "Zoo"}})");
        QCOMPARE(labels(BookmarksStore(m_file).destination()->waypoints), (QStringList{"Zoo", "Zoo"}));
    }

    void brokenFileIsKept_data() {
        QTest::addColumn<QByteArray>("data");
        QTest::newRow("empty") << QByteArray();
        QTest::newRow("zeros") << QByteArray(500, '\0');
        QTest::newRow("cut off") << QByteArray(R"({"favourites": [{"label": "Zoo", "lat": 5)");
        QTest::newRow("array") << QByteArray("[1, 2]");
    }
    void brokenFileIsKept() {
        QFETCH(QByteArray, data);
        const QString file = m_dir->filePath("bookmarks.json");
        write(file, data);
        BookmarksStore store(file);
        /* the files of an old version are not imported again */
        QVERIFY(!store.isNew());
        QVERIFY(store.favourites().isEmpty());
        QCOMPARE(read(file + ".broken"), data);
        QVERIFY(store.addFavourite(zoo));
        QCOMPARE(labels(BookmarksStore(file).favourites()), QStringList{"Zoo"});
    }

    void skipsInvalidPlaces() {
        const QString file = m_dir->filePath("bookmarks.json");
        write(file, R"({"favourites": [{"label": "no position"}, {"label": "a", "lat": 91, "lng": 0}, 5, null,
            {"label": "b", "lat": "1", "lng": 0}, {"label": "Zoo", "lat": 52, "lng": 13}],
            "recents": {}, "home": [], "destination": {"waypoints": [1]}, "center": "x"})");
        const BookmarksStore store(file);
        QCOMPARE(labels(store.favourites()), QStringList{"Zoo"});
        QVERIFY(store.recents().isEmpty());
        QVERIFY(!store.home() && !store.destination() && !store.center());
    }

    void keepsUnknownData() {
        const QString file = m_dir->filePath("bookmarks.json");
        write(file, R"({"future": {"a": [1, 2]}, "favourites": []})");
        BookmarksStore(file).addFavourite(zoo);
        const QJsonObject root = QJsonDocument::fromJson(read(file)).object();
        QCOMPARE(root["future"]["a"][1].toInt(), 2);
        QCOMPARE(root["favourites"][0]["label"].toString(), "Zoo");
    }

    /** What isn't in the file wouldn't be there after the next start, so the user has to know it */
    void tellsIfHomeIsNotSaved() {
        BookmarksStore store(m_file);
        QVERIFY(QDir().mkpath(m_file)); /* there can't be a file with this name */
        QSignalSpy changed(&store, &BookmarksStore::bookmarksChanged);
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("Can't save"));
        QVERIFY(!store.setHome(zoo));
        QVERIFY(!store.home());
        QCOMPARE(changed.size(), 0);

        QVERIFY(QDir().rmdir(m_file));
        QVERIFY(store.setHome(zoo));
        QVERIFY(store.setWork(park));
        QCOMPARE(changed.size(), 2);
        QCOMPARE(BookmarksStore(m_file).home()->label, "Zoo");

        /* the old one is still there */
        QVERIFY(QFile::remove(m_file));
        QVERIFY(QDir().mkpath(m_file));
        for (int i = 0; i < 2; i++) QTest::ignoreMessage(QtWarningMsg, QRegularExpression("Can't save"));
        QVERIFY(!store.setHome(harbour));
        QVERIFY(!store.setWork({}));
        QCOMPARE(store.home()->label, "Zoo");
        QCOMPARE(store.work()->label, park.label);

        /* and what has failed isn't written later */
        QVERIFY(QDir().rmdir(m_file));
        store.addFavourite(harbour);
        QCOMPARE(BookmarksStore(m_file).home()->label, "Zoo");
        QCOMPARE(BookmarksStore(m_file).work()->label, park.label);
    }

    /** The interface reads the places while another thread writes them */
    void readingDoesNotWaitForTheDisk() {
        BookmarksStore store(m_file);
        QVERIFY(QDir().mkpath(m_file));
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("Can't save"));
        std::atomic<bool> begins = false, ends = false;
        std::thread writer([&] {
            begins = true;
            store.setHome(zoo); /* tries it for more than 200 ms */
            ends = true;
        });
        while (!begins) std::this_thread::yield();
        QElapsedTimer passed;
        passed.start();
        int count = 0;
        for (; passed.elapsed() < 50; count++) store.home();
        const bool had_ended = ends;
        writer.join();
        QVERIFY(!had_ended);
        QVERIFY2(count > 100, qPrintable(QString::number(count)));
    }

    void severalThreads() {
        BookmarksStore store(m_file);
        store.setRecentsLimit(0);
        std::vector<std::thread> threads;
        for (int thread = 0; thread < 4; thread++) {
            threads.emplace_back([&store, thread] {
                for (int i = 0; i < 10; i++)
                    store.addRecent({QString("%1 %2").arg(thread).arg(i), {i + 0.5, thread + 0.5}});
            });
        }
        for (std::thread &thread : threads) thread.join();
        QCOMPARE(store.recents().size(), 40);
        QCOMPARE(BookmarksStore(m_file).recents().size(), 40);
    }

    void defaultFile() {
        /* on Linux it depends on HOME */
        const auto standard = [] {
            return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/bookmarks.json";
        };
        qunsetenv("NAVIT_USER_DATADIR");
        QCOMPARE(BookmarksStore::defaultFile(), standard());
        qputenv("HOME", m_dir->path().toUtf8());
        qputenv("NAVIT_USER_DATADIR", (m_dir->path() + "/.navit").toUtf8());
        QCOMPARE(BookmarksStore::defaultFile(), standard());
        qputenv("NAVIT_USER_DATADIR", (m_dir->path() + "/other").toUtf8());
        QCOMPARE(BookmarksStore::defaultFile(), m_dir->path() + "/other/bookmarks.json");
        qunsetenv("NAVIT_USER_DATADIR");
    }

    void importsOldFiles() {
        const QByteArray bookmarks =
            "type=bookmark_folder label=\"Holiday\" path=\"/\"\n"
            "mg:0x13835e 0x5d5576 type=bookmark label=\"Beach\" path=\"Holiday\"\n"
            "mg:0x13835f 0x5d5577 type=bookmark label=\"Old Town\"\n";
        const QByteArray destinations =
            "mg:0x13835e 0x5d5576 type=former_destination label=\"First\"\n"
            "mg:0x13835f 0x5d5599 type=former_destination label=\"Second\"\n"
            "type=former_itinerary label=\"Second\"\n"
            "mg:0x13835e 0x5d5576\n"
            "mg:0x13835f 0x5d5599\n";
        write(m_dir->filePath("bookmark.txt"), bookmarks);
        write(m_dir->filePath("destination.txt"), destinations);
        write(m_dir->filePath("center.txt"), "mg: 0x13835e 0x5d5576\n");
        {
            BookmarksStore store(m_file);
            import_old_bookmarks(store, m_dir->path());
        }
        const BookmarksStore store(m_file);
        QCOMPARE(labels(store.favourites()), (QStringList{"Beach", "Old Town"}));
        QVERIFY(from_geo(projection_mg, store.favourites()[0].geo) == (Point2i{0x13835e, 0x5d5576}));
        QCOMPARE(labels(store.recents()), (QStringList{"Second", "First"}));
        QVERIFY(store.destination());
        QCOMPARE(labels(store.destination()->waypoints), (QStringList{"Second", "Second"}));
        QVERIFY(from_geo(projection_mg, *store.center()) == (Point2i{0x13835e, 0x5d5576}));
        /* the old files are still there */
        QCOMPARE(read(m_dir->filePath("bookmark.txt")), bookmarks);

        /* the navigation was stopped */
        write(m_dir->filePath("destination.txt"), destinations + "# navigation stopped\n");
        BookmarksStore stopped(m_dir->filePath("stopped.json"));
        import_old_bookmarks(stopped, m_dir->path());
        QCOMPARE(stopped.recents().size(), 2);
        QVERIFY(!stopped.destination());

        BookmarksStore nothing(m_dir->filePath("nothing.json"));
        import_old_bookmarks(nothing, m_dir->filePath("missing"));
        QVERIFY(!QFile::exists(m_dir->filePath("nothing.json")));
    }
};

QTEST_GUILESS_MAIN(TestBookmarks)
#include "testBookmarks.moc"
