#include <algorithm>
#include <atomic>
#include <memory>
#include <optional>

#include <QAbstractItemModelTester>
#include <QGuiApplication>
#include <QPersistentModelIndex>
#include <QScopeGuard>
#include <QSemaphore>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include "core/map_manager.h"
#include "graphics/gui/mapscontroller.h"
#include "graphics/gui/navitregionsmodel.h"
#include "map_fixture.h"
#include "map_offer.h"
#include "runtime_paths.h"

/** In ms, for what has to happen. It is only that long if something is wrong. */
static constexpr int long_time = 30000 * slower;

static constexpr qint64 first_build = 2026110101, second_build = 2026120101;

/** What the user can read and do on the screen for maps, without a window */
class TestRegionsModel : public QObject {
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<MapOffer> m_offer;
    std::unique_ptr<MapManager> m_manager;
    std::unique_ptr<MapsController> m_maps;
    std::unique_ptr<NavitRegionsModel> m_model;
    std::unique_ptr<QAbstractItemModelTester> m_tester;

    void start(const std::optional<MapManagerOptions> &options = std::nullopt) {
        stop();
        const MapManagerOptions used = options.value_or(m_offer->options());
        m_manager = std::make_unique<MapManager>(m_dir->filePath("maps"), used);
        m_maps = std::make_unique<MapsController>();
        m_maps->setManager(m_manager.get());
        m_model = std::make_unique<NavitRegionsModel>();
        m_model->setMaps(m_maps.get());
        m_tester = std::make_unique<QAbstractItemModelTester>(
            m_model.get(), QAbstractItemModelTester::FailureReportingMode::QtTest);
        /* nobody knows the space of a card that isn't there */
        const char *const last = used.store.may_create_folder ? "space" : "server";
        QTRY_VERIFY_WITH_TIMEOUT(m_model->rowOf(last) > 0, long_time);
    }
    void stop() {
        m_tester.reset();
        m_model.reset();
        m_maps.reset();
        m_manager.reset();
    }
    /** Start, load the list and trust its maker */
    void startWithList(const std::optional<MapManagerOptions> &options = std::nullopt) {
        start(options);
        if (QTest::currentTestFailed()) return;
        tap("server");
        QTRY_VERIFY_WITH_TIMEOUT(!m_maps->question().isEmpty(), long_time);
        m_maps->answer(m_maps->question()["key"].toString(), true);
        QTRY_VERIFY_WITH_TIMEOUT(m_manager->catalog(), long_time);
    }

    QVariant get(const QString &key, int role) const {
        const int row = m_model->rowOf(key);
        return row < 0 ? QVariant() : m_model->data(m_model->index(row), role);
    }
    /** With usual spaces, also between a number and its unit */
    QString text(const QString &key, int role = NavitRegionsModel::DetailRole) const {
        return get(key, role).toString().replace(QChar::Nbsp, ' ');
    }
    QString action(const QString &key) const {
        return get(key, NavitRegionsModel::ActionRole).toMap()["action"].toString();
    }
    QStringList moreActions(const QString &key) const {
        QStringList ret;
        for (const QVariant &entry : get(key, NavitRegionsModel::MoreActionsRole).toList())
            ret << entry.toMap()["action"].toString();
        return ret;
    }
    QStringList keys(const QString &start = {}) const {
        QStringList ret;
        for (int i = 0; i < m_model->count(); i++) {
            const QString key = m_model->data(m_model->index(i), NavitRegionsModel::KeyRole).toString();
            if (key.startsWith(start)) ret << key;
        }
        return ret;
    }
    /** The button of a row */
    void tap(const QString &key) {
        QVERIFY2(!action(key).isEmpty(), qPrintable(key));
        m_maps->run(action(key), text(key, NavitRegionsModel::RegionRole));
    }
    void toggle(const QString &key) { m_model->toggle(m_model->rowOf(key)); }
    MapState state(const QString &region) const {
        const std::optional<MapRegion> found = m_manager->region(region);
        return found ? found->state : MapState::Available;
    }
    void install(const QString &region) {
        QVERIFY(m_manager->install(region));
        QTRY_VERIFY2_WITH_TIMEOUT(
            state(region) == MapState::Installed, qPrintable(m_manager->region(region)->problem.text()), long_time);
    }

   private slots:
    void initTestCase() { QVERIFY(MapFixture::init()); }
    void init() {
        qputenv("LC_ALL", "en_GB");
        m_dir = std::make_unique<QTemporaryDir>();
        QVERIFY(m_dir->isValid());
        m_offer = std::make_unique<MapOffer>();
        m_offer->addExamples(first_build);
    }
    void cleanup() {
        stop();
        m_offer.reset();
    }

    /** To look at the screen isn't a reason to ask a server */
    void loadsNothingByItself() {
        start();
        QCOMPARE(keys(), (QStringList{"own", "none", "space", "all", "server", "switch/updates"}));
        QCOMPARE(get("switch/updates", NavitRegionsModel::ActiveRole), false);
        QTest::qWait(100);
        QVERIFY(m_offer->server.http.requests.isEmpty());
        QVERIFY(text("server").contains("127.0.0.1"));
        QCOMPARE(action("server"), "loadList");
        QVERIFY(text("server", NavitRegionsModel::ProblemRole).isEmpty());
        QVERIFY(m_maps->status().isEmpty() && m_maps->question().isEmpty());
        QCOMPARE(m_model->searchRow(), -1);
    }

    void saysThatThereIsNoServer() {
        MapManagerOptions options = m_offer->options();
        options.catalog = QUrl();
        start(options);
        QVERIFY(text("server").startsWith("No server for maps is set"));
        QVERIFY(action("server").isEmpty());
        QVERIFY(text("server", NavitRegionsModel::ProblemRole).isEmpty());
        QVERIFY(m_maps->status().isEmpty());
        QCOMPARE(keys(), (QStringList{"own", "none", "space", "all", "server"}));
    }

    /** Once, when there is a map that can have updates. The answer can be changed later. */
    void offersToLookForUpdates() {
        startWithList();
        QCOMPARE(m_model->rowOf("offer"), -1);
        install("gb-wls");
        QVERIFY(text("offer").contains("127.0.0.1"));
        QCOMPARE(moreActions("offer"), (QStringList{"checkUpdates", "ignoreUpdates"}));
        QCOMPARE(m_model->rowOf("switch/updates"), -1); /* the same question twice */
        m_maps->run("ignoreUpdates");
        QCOMPARE(m_model->rowOf("offer"), -1);
        QCOMPARE(get("switch/updates", NavitRegionsModel::ActiveRole), false);
        tap("switch/updates");
        QCOMPARE(get("switch/updates", NavitRegionsModel::ActiveRole), true);
        QVERIFY(text("server").contains("last looked for updates"));
        tap("switch/updates");
        QCOMPARE(get("switch/updates", NavitRegionsModel::ActiveRole), false);
        /* nobody knows the network here */
        QCOMPARE(m_model->rowOf("switch/wifi"), -1);
    }

    /** There is no manager without a folder for maps */
    void isEmptyWithoutAManager() {
        MapsController maps;
        NavitRegionsModel model;
        model.setMaps(&maps);
        QCOMPARE(model.count(), 0);
        QVERIFY(!maps.isAvailable());
        maps.run("install", "gb-wls");
        maps.answer("x", true);
        QVERIFY(maps.confirmation("remove", "gb-wls").isEmpty());
        model.setMaps(nullptr);
    }

    void hasATreeOfRegions() {
        startWithList();
        /* groups are closed first */
        QCOMPARE(keys("all/"), (QStringList{"all/de", "all/gb"}));
        QCOMPARE(text("all/gb"), "Maps: 4");
        QCOMPARE(text("all/de"), "Maps: 3");
        toggle("all/gb");
        QCOMPARE(
            keys("all/"), (QStringList{"all/de", "all/gb", "all/gb-ang", "all/gb-eng", "all/gb-sct", "all/gb-wls"}));
        toggle("all/de");
        QCOMPARE(keys("all/de"), (QStringList{"all/de", "all/de-mv", "all/de-south"}));
        toggle("all/de-south");
        QCOMPARE(keys("all/de"), (QStringList{"all/de", "all/de-mv", "all/de-south", "all/de-bw", "all/de-by"}));
        QCOMPARE(get("all/de-by", NavitRegionsModel::DepthRole).toInt(), 2);
        QCOMPARE(text("all/gb-wls"), QString::fromUtf8("161 MB · 1 Nov 2026"));
        QCOMPARE(text("all/gb-eng"), QString::fromUtf8("1.3 GB · 1 Nov 2026"));
        QCOMPARE(action("all/gb-wls"), "install");
        toggle("all/de");
        QCOMPARE(keys("all/de"), QStringList("all/de"));
        /* what was open in it is still open later */
        toggle("all/de");
        QCOMPARE(keys("all/de").size(), 5);
    }

    void usesTheLanguageOfTheUser() {
        qputenv("LC_ALL", "de_DE");
        startWithList();
        QCOMPARE(text("all/gb", NavitRegionsModel::NameRole), QString::fromUtf8("Großbritannien"));
        toggle("all/gb");
        QCOMPARE(text("all/gb-sct", NavitRegionsModel::NameRole), "Schottland");
        toggle("all/de");
        /* Sued... is behind Mecklenburg, the umlaut is no letter of its own */
        QCOMPARE(keys("all/de"), (QStringList{"all/de", "all/de-mv", "all/de-south"}));
        QCOMPARE(text("all/de-south", NavitRegionsModel::NameRole), QString::fromUtf8("Süddeutschland"));
    }

    void searches_data() {
        QTest::addColumn<QString>("typed");
        QTest::addColumn<QStringList>("found");
        const QStringList german{"all/de-bw", "all/de-by", "all/de-mv"};
        QTest::newRow("beginning") << "wal" << QStringList{"all/gb-wls"};
        QTest::newRow("case") << "WALES" << QStringList{"all/gb-wls"};
        QTest::newRow("another language") << "cymru" << QStringList{"all/gb-wls"};
        QTest::newRow("without the accent") << "ynys mon" << QStringList{"all/gb-ang"};
        QTest::newRow("with an accent") << QString::fromUtf8("wáles") << QStringList{"all/gb-wls"};
        QTest::newRow("umlaut") << "wurttemberg" << QStringList{"all/de-bw"};
        QTest::newRow("group") << "germany" << german;
        QTest::newRow("group in German") << "deutschland" << german;
        QTest::newRow("group and region") << "germany bav" << QStringList{"all/de-by"};
        QTest::newRow("nothing") << "atlantis" << QStringList{};
        QTest::newRow("only in the middle") << "ales" << QStringList{};
    }
    void searches() {
        QFETCH(const QString, typed);
        QFETCH(const QStringList, found);
        startWithList();
        const QStringList before = keys();
        QVERIFY(m_model->searchRow() == m_model->rowOf("all") && m_model->searchRow() > 0);
        m_model->setSearch(typed);
        QCOMPARE(keys(), found.isEmpty() ? QStringList("nothing") : found);
        m_model->setSearch("  ");
        QCOMPARE(keys(), before);
    }

    /** Nobody loses his place in the list because something is loaded */
    void rowsStayWhileAMapIsLoaded() {
        startWithList();
        m_manager->setChecksUpdates(false); /* so that it isn't offered */
        toggle("all/gb");
        const QPersistentModelIndex wales = m_model->index(m_model->rowOf("all/gb-wls"));
        QSignalSpy reset(m_model.get(), &QAbstractItemModel::modelReset);
        QSignalSpy inserted(m_model.get(), &QAbstractItemModel::rowsInserted);
        QSignalSpy removed(m_model.get(), &QAbstractItemModel::rowsRemoved);
        QSignalSpy moved(m_model.get(), &QAbstractItemModel::rowsMoved);

        FileServer &http = m_offer->server.http;
        /* the manifest, and the first bytes of the tiles */
        http.answers = {{}, {.silent_after = 100}};
        tap("all/gb-wls");
        QTRY_VERIFY_WITH_TIMEOUT(m_model->rowOf("own/gb-wls") > 0 && text("own/gb-wls").contains(" of "), long_time);
        QCOMPARE(action("own/gb-wls"), "pause");
        QVERIFY(get("own/gb-wls", NavitRegionsModel::ProgressRole).toDouble() >= 0);
        QVERIFY(m_maps->isBusy());
        QVERIFY2(m_maps->status().startsWith("Downloading Wales, "), qPrintable(m_maps->status()));
        QCOMPARE(moreActions("own/gb-wls"), QStringList());
        toggle("own/gb-wls");
        QCOMPARE(moreActions("own/gb-wls"), QStringList("cancel"));

        tap("own/gb-wls");
        QTRY_COMPARE_WITH_TIMEOUT(action("own/gb-wls"), "resume", long_time);
        QCOMPARE(m_maps->status(), "Paused: Wales");
        QVERIFY(!m_maps->isBusy());
        tap("own/gb-wls");
        QTRY_COMPARE_WITH_TIMEOUT(int(state("gb-wls")), int(MapState::Installed), long_time);
        QCOMPARE(m_maps->status(), "Ready: Wales");
        m_maps->seen();
        QVERIFY(m_maps->status().isEmpty());

        QVERIFY(wales.isValid());
        QCOMPARE(wales.row(), m_model->rowOf("all/gb-wls"));
        QVERIFY(text("all/gb-wls").startsWith("Installed"));
        QVERIFY(action("all/gb-wls").isEmpty());
        QCOMPARE(text("all/gb"), QString::fromUtf8("Maps: 4 · Installed: 1"));
        QVERIFY(reset.isEmpty() && moved.isEmpty());
        /* only the map itself instead of the row that there is none */
        QCOMPARE(inserted.size(), 1);
        QCOMPARE(removed.size(), 1);
        QVERIFY(get("own/gb-wls", NavitRegionsModel::OpenRole).toBool());
        QCOMPARE(moreActions("own/gb-wls"), QStringList("remove"));
    }

    /** Whether the new map was found already or not. With a slow card that takes a while. */
    void rowStaysWhenItIsInstalled() {
        std::atomic<bool> is_last = false, is_waiting = false;
        QSemaphore goes_on;
        MapManagerOptions options = m_offer->options();
        options.store.at_step = [&](const char *step) {
            if (step == QByteArray("open the new map")) is_last = true;
            if (is_last && step == QByteArray("after the list") && !is_waiting.exchange(true)) goes_on.acquire();
        };
        const auto end = qScopeGuard([&] {
            goes_on.release();
            stop();
        });
        startWithList(options);
        m_manager->setChecksUpdates(false);
        m_model->setPlaces({GeoCoord{.lat = 51.48, .lng = -3.18}}, {});
        tap("suggested/gb-wls");
        QTRY_VERIFY_WITH_TIMEOUT(is_waiting, long_time);
        const QStringList before = keys();
        QVERIFY(before.contains("own/gb-wls") && !before.contains("suggestions"));
        QSignalSpy inserted(m_model.get(), &QAbstractItemModel::rowsInserted);
        QSignalSpy removed(m_model.get(), &QAbstractItemModel::rowsRemoved);
        /* that is what a timer does */
        emit m_manager->regionChanged("gb-wls");
        emit m_manager->spaceChanged();
        QCOMPARE(keys(), before);
        goes_on.release();
        QTRY_COMPARE_WITH_TIMEOUT(int(state("gb-wls")), int(MapState::Installed), long_time);
        QCOMPARE(keys(), before);
        QVERIFY(inserted.isEmpty() && removed.isEmpty());
    }

    /** There can be thousands of regions, and a map is drawn at the same time */
    void onlyLooksAtTheRowsOfADownload() {
        startWithList();
        toggle("all/gb");
        m_offer->server.http.answers = {{}, {.silent_after = 100}};
        tap("all/gb-wls");
        QTRY_VERIFY_WITH_TIMEOUT(text("own/gb-wls").contains(" of "), long_time);
        QSignalSpy all(m_maps.get(), SIGNAL(changed()));
        QSignalSpy progress(m_maps.get(), SIGNAL(progressChanged(QString)));
        QVERIFY(all.isValid() && progress.isValid());
        const int revision = m_maps->revision();
        emit m_manager->regionChanged("gb-wls");
        QCOMPARE(all.size(), 0);
        QCOMPARE(progress.size(), 1);
        QCOMPARE(m_maps->revision(), revision);
    }

    /** Nobody throws away a long download by mistake */
    void asksBeforeItDeletesADownload() {
        MapManagerOptions options = m_offer->options();
        options.store.free_space = [] { return qint64(1'000'000'000); };
        startWithList(options);
        FileServer &http = m_offer->server.http;
        toggle("all/gb");
        http.answers = {{}, {.silent_after = 100}};
        tap("all/gb-wls");
        QTRY_VERIFY_WITH_TIMEOUT(m_manager->region("gb-wls")->loaded == 100, long_time);
        QVERIFY(m_maps->confirmation("cancel", "gb-wls").isEmpty());
        QVERIFY(m_maps->confirmation("install", "gb-wls").isEmpty());
        QVERIFY(m_maps->confirmation("pause", "gb-wls").isEmpty());
        m_maps->run("cancel", "gb-wls");
        QTRY_COMPARE_WITH_TIMEOUT(int(state("gb-wls")), int(MapState::Available), long_time);

        constexpr qint64 much = 6'000'000;
        m_offer->add(MapOffer::wales(), second_build, true, 8'000'000);
        m_offer->publish();
        tap("server");
        QTRY_VERIFY_WITH_TIMEOUT(!m_manager->isLoadingCatalog(), long_time);
        http.answers = {{}, {.silent_after = much}};
        tap("all/gb-wls");
        QTRY_VERIFY_WITH_TIMEOUT(m_manager->region("gb-wls")->loaded == much, long_time);
        QVariantMap question = m_maps->confirmation("cancel", "gb-wls");
        const auto text_of = [&] { return question["text"].toString().replace(QChar::Nbsp, ' '); };
        QCOMPARE(question["title"].toString(), "Cancel the download of Wales?");
        QVERIFY2(text_of().startsWith("6 MB ") && text_of().contains("Pause"), qPrintable(text_of()));

        tap("own/gb-wls");
        QTRY_COMPARE_WITH_TIMEOUT(action("own/gb-wls"), "resume", long_time);
        const QString paused = QString::fromUtf8("Paused · 6 MB of 161 MB · 1 Dec 2026");
        QCOMPARE(text("own/gb-wls"), paused);
        QVERIFY(get("own/gb-wls", NavitRegionsModel::ProgressRole).toDouble() > 0);
        question = m_maps->confirmation("cancel", "gb-wls");
        QVERIFY2(text_of().startsWith("6 MB ") && !text_of().contains("Pause"), qPrintable(text_of()));

        /* it is still known after a restart */
        startWithList(options);
        QTRY_COMPARE_WITH_TIMEOUT(text("own/gb-wls"), paused, long_time);
        m_maps->run("cancel", "gb-wls");
        QTRY_COMPARE_WITH_TIMEOUT(int(state("gb-wls")), int(MapState::Available), long_time);
        QCOMPARE(m_manager->region("gb-wls")->loaded, 0);
    }

    void saysThatAMapCantBeOpened() {
        startWithList();
        install("gb-wls");
        stop();
        const QStringList folders = QDir(m_dir->filePath("maps/gb-wls")).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
        QVERIFY(QFile::resize(m_dir->filePath("maps/gb-wls/" + folders.value(0) + "/tiles.pmtiles"), 2));
        start();
        QCOMPARE(text("own/gb-wls", NavitRegionsModel::ProblemRole), "This map can't be opened any more.");
        QVERIFY(text("own/gb-wls", NavitRegionsModel::AdviceRole).startsWith("Refresh the list"));
        QVERIFY(action("own/gb-wls").isEmpty());
        toggle("own/gb-wls");
        /* nothing is being installed that could be cancelled */
        QCOMPARE(moreActions("own/gb-wls"), QStringList("remove"));

        startWithList();
        QVERIFY(text("own/gb-wls", NavitRegionsModel::AdviceRole).startsWith("Download it again."));
        QVERIFY(text("own/gb-wls").startsWith("161 MB"));
        tap("own/gb-wls");
        QTRY_COMPARE_WITH_TIMEOUT(int(state("gb-wls")), int(MapState::Installed), long_time);
        QVERIFY(text("own/gb-wls", NavitRegionsModel::ProblemRole).isEmpty());
    }

    void updatesAndDeletes() {
        startWithList();
        install("gb-wls");
        install("gb-sct");
        m_offer->addExamples(second_build);
        tap("server");
        QTRY_COMPARE_WITH_TIMEOUT(action("own/gb-wls"), "install", long_time);
        QCOMPARE(keys("own"), (QStringList{"own", "own/gb-sct", "own/gb-wls"}));
        QVERIFY(text("own/gb-wls").endsWith(QString::fromUtf8("1 Nov 2026 · Update: up to 161 MB")));
        QVERIFY(text("own/gb-wls", NavitRegionsModel::MoreRole).contains("1 Dec 2026"));
        QCOMPARE(text("updates"), "Updates: 2, up to 563 MB together");
        m_maps->seen();
        QCOMPARE(m_maps->status(), "Updates: 2");
        tap("updates");
        QTRY_VERIFY_WITH_TIMEOUT(
            state("gb-wls") == MapState::Installed && state("gb-sct") == MapState::Installed, long_time);
        QCOMPARE(m_model->rowOf("updates"), -1);
        QVERIFY(text("own/gb-wls").endsWith("1 Dec 2026"));

        const QVariantMap question = m_maps->confirmation("remove", "gb-wls");
        QCOMPARE(question["title"].toString(), "Delete the map of Wales?");
        QVERIFY(question["text"].toString().contains("download it again"));
        m_maps->run("remove", question["key"].toString());
        QTRY_COMPARE_WITH_TIMEOUT(m_model->rowOf("own/gb-wls"), -1, long_time);
        toggle("all/gb");
        QCOMPARE(action("all/gb-wls"), "install");
    }

    void checksTheFiles() {
        /* otherwise the space of the disk can change, and then everything is looked at anyway */
        MapManagerOptions options = m_offer->options();
        options.store.free_space = [] { return qint64(4'000'000'000); };
        startWithList(options);
        install("gb-wls");
        QCOMPARE(action("space"), "check");
        tap("space");
        QTRY_VERIFY_WITH_TIMEOUT(text("space").contains("nothing is damaged"), long_time);
        install("gb-ang");
        QTRY_VERIFY2_WITH_TIMEOUT(
            !text("space").contains("nothing is damaged"), "Nobody has checked the new one", long_time);

        const QStringList folders = QDir(m_dir->filePath("maps/gb-wls")).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
        QCOMPARE(folders.size(), 1);
        QFile tiles(m_dir->filePath("maps/gb-wls/" + folders.first() + "/tiles.pmtiles"));
        QVERIFY(tiles.open(QIODevice::ReadWrite) && tiles.seek(tiles.size() - 1) && tiles.write("x") == 1);
        tiles.close();
        tap("space");
        QTRY_VERIFY_WITH_TIMEOUT(!text("own/gb-wls", NavitRegionsModel::ProblemRole).isEmpty(), long_time);
        QTRY_COMPARE_WITH_TIMEOUT(action("space"), "check", long_time);
        QVERIFY(!text("space").contains("nothing is damaged"));
        QCOMPARE(action("own/gb-wls"), "install");
    }

    /** Before the download, but the user can still try it */
    void saysWhatDoesNotFit() {
        MapManagerOptions options = m_offer->options();
        options.store.free_space = [] { return qint64(300'000'000); };
        startWithList(options);
        toggle("all/gb");
        QTRY_VERIFY_WITH_TIMEOUT(m_manager->freeSpace() >= 0, long_time);
        QTRY_COMPARE_WITH_TIMEOUT(
            text("all/gb-sct", NavitRegionsModel::ProblemRole), "It doesn't fit, 355 MB more are needed.", long_time);
        QVERIFY(!text("all/gb-sct", NavitRegionsModel::AdviceRole).isEmpty());
        QVERIFY(text("all/gb-wls", NavitRegionsModel::ProblemRole).isEmpty());
        QCOMPARE(text("space"), "300 MB are free.");
    }

    /** Nothing is made at the place where a card was mounted. The problem is the first row, and is gone with it. */
    void saysThatTheCardIsMissing() {
        MapManagerOptions options = m_offer->options();
        options.store.may_create_folder = false;
        startWithList(options);
        QVERIFY(m_manager->install("gb-wls"));
        QTRY_COMPARE_WITH_TIMEOUT(m_model->rowOf("problem"), 0, long_time);
        QCOMPARE(text("problem", NavitRegionsModel::ProblemRole), "The storage with the maps isn't there.");
        QVERIFY(!text("problem", NavitRegionsModel::AdviceRole).isEmpty());
        QVERIFY(QDir().mkpath(m_dir->filePath("maps")));
        install("gb-wls");
        QCOMPARE(m_model->rowOf("problem"), -1);
    }

    void asksAboutTheMaker() {
        start();
        tap("server");
        QTRY_VERIFY_WITH_TIMEOUT(!m_maps->question().isEmpty(), long_time);
        QVariantMap question = m_maps->question();
        const QString key = QString::fromLatin1(m_offer->server.key.open.toHex());
        const auto numbers = [&] { return question["details"].toString().remove(' '); };
        QVERIFY(question["text"].toString().contains("\"Testers\""));
        QVERIFY(!question["title"].toString().contains(key.left(4)));
        QVERIFY(!question["text"].toString().contains(key.left(4)));
        QVERIFY(numbers().contains(key));
        QCOMPARE(question["warning"].toBool(), false);
        QVERIFY(m_maps->isStatusProblem());
        /* an answer to something else isn't one */
        m_maps->answer("gb-wls/" + key, true);
        QCOMPARE(m_maps->question(), question);
        m_maps->answer(question["key"].toString(), false);
        QTRY_VERIFY_WITH_TIMEOUT(m_maps->question().isEmpty(), long_time);
        QVERIFY(!m_manager->catalog());

        tap("server");
        QTRY_VERIFY_WITH_TIMEOUT(!m_maps->question().isEmpty(), long_time);
        m_maps->answer(m_maps->question()["key"].toString(), true);
        QTRY_VERIFY_WITH_TIMEOUT(m_manager->catalog(), long_time);
        /* once for each maker */
        install("gb-wls");
        tap("server");
        QTRY_VERIFY_WITH_TIMEOUT(!m_manager->isLoadingCatalog(), long_time);
        QVERIFY(m_maps->question().isEmpty());

        m_offer->server.key = Publishing::Key::example(2);
        m_offer->addExamples(second_build);
        tap("server");
        QTRY_VERIFY_WITH_TIMEOUT(!m_maps->question().isEmpty(), long_time);
        question = m_maps->question();
        QCOMPARE(question["title"].toString(), "The maps are from somebody else now");
        QCOMPARE(question["warning"].toBool(), true);
        QVERIFY(numbers().contains(QString::fromLatin1(m_offer->server.key.open.toHex())));
    }

    void saysWhatIsWrongWithTheServer() {
        start();
        const auto problem = [this] { return text("server", NavitRegionsModel::ProblemRole); };
        FileServer &http = m_offer->server.http;
        const QByteArray list = http.files.take("/maps/catalog.json");
        tap("server");
        QTRY_COMPARE_WITH_TIMEOUT(problem(), "There is no list of maps on this server.", long_time);
        QCOMPARE(action("server"), "loadList");
        QVERIFY(!text("server", NavitRegionsModel::AdviceRole).isEmpty());

        http.files["/maps/catalog.json"] = "{}";
        tap("server");
        QTRY_VERIFY_WITH_TIMEOUT(!problem().isEmpty() && !problem().startsWith("There is no list"), long_time);

        const quint16 port = http.port();
        http.stop();
        tap("server");
        QTRY_COMPARE_WITH_TIMEOUT(problem(), "There is no connection to the server.", long_time);
        QVERIFY(http.start(port));
        http.files["/maps/catalog.json"] = list;
        tap("server");
        QTRY_VERIFY_WITH_TIMEOUT(!m_maps->question().isEmpty(), long_time);
        QVERIFY(problem().isEmpty());
    }

    void suggestsWhatIsNear() {
        startWithList();
        const GeoCoord cardiff{.lat = 51.48, .lng = -3.18}, munich{.lat = 48.14, .lng = 11.58};
        m_model->setPlaces({cardiff}, {munich});
        /* the smallest one first, nobody knows the real borders yet */
        QCOMPARE(keys("suggested/"), (QStringList{"suggested/gb-wls", "suggested/gb-eng", "suggested/de-by"}));
        QVERIFY(text("suggested/gb-wls").startsWith("Near your position"));
        QVERIFY(text("suggested/de-by").startsWith("Near your destination"));
        QVERIFY(m_model->rowOf("suggestions") < m_model->rowOf("all"));
        /* the right one is known then */
        tap("suggested/gb-wls");
        QTRY_COMPARE_WITH_TIMEOUT(keys("suggested/"), QStringList("suggested/de-by"), long_time);
        QTRY_COMPARE_WITH_TIMEOUT(int(state("gb-wls")), int(MapState::Installed), long_time);
        /* it can have the place, that is known when the program has opened it */
        QCOMPARE(keys("suggested/"), QStringList("suggested/de-by"));
        const QStringList folders = QDir(m_dir->filePath("maps/gb-wls")).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
        m_manager->setMapsInUse({m_dir->filePath("maps/gb-wls/" + folders.value(0))});
        QTRY_COMPARE_WITH_TIMEOUT(keys("suggested/"), (QStringList{"suggested/gb-eng", "suggested/de-by"}), long_time);
        m_model->setPlaces({}, {});
        QCOMPARE(m_model->rowOf("suggestions"), -1);
        m_model->setPlaces({GeoCoord{.lat = 0, .lng = -30}}, {});
        QCOMPARE(m_model->rowOf("suggestions"), -1);
    }

    /** Without a server, and with the same question as for one */
    void offersMapsOfAStick() {
        const QString stick = m_dir->filePath("stick");
        QVERIFY(QDir().mkpath(stick));
        MapManagerOptions options = m_offer->options();
        options.catalog = QUrl();
        options.settings_file = m_dir->filePath("settings.json");
        options.drives = [stick] { return std::vector<StorageDrive>{{.folder = stick, .name = "STICK"}}; };
        start(options);
        QTRY_VERIFY_WITH_TIMEOUT(m_manager->hasLookedForFiles(), long_time);
        QVERIFY(text("files").contains(".waypack"));
        QCOMPARE(action("files"), "lookForFiles");

        const QString path = stick + "/gb-wls.waypack", broken = stick + "/gb-ang.waypack",
                      other = stick + "/x.waypack";
        const auto write = [](const QString &name, const QByteArray &data) {
            return VectorMap::Archive::writeFile(name, data);
        };
        QVERIFY(write(path, m_offer->file(MapOffer::wales(), first_build)));
        const QByteArray anglesey = m_offer->file(MapOffer::examples()[3], first_build);
        QVERIFY(write(broken, anglesey.first(anglesey.size() - 1500)) && write(other, "x"));
        tap("files");
        QTRY_VERIFY_WITH_TIMEOUT(m_manager->files().size() == 3, long_time);
        const QString wales = "file/" + path;
        QCOMPARE(keys("file"), (QStringList{"files", "file/" + broken, wales, "file/" + other}));
        QCOMPARE(text(wales, NavitRegionsModel::NameRole), "Wales");
        QVERIFY2(text(wales).endsWith(QString::fromUtf8("1 Nov 2026 · STICK")), qPrintable(text(wales)));
        QCOMPARE(action(wales), "installFile");
        for (const QString &file : {broken, other}) {
            QCOMPARE(
                text("file/" + file, NavitRegionsModel::ProblemRole),
                "The file with the map is damaged or incomplete.");
            QVERIFY(!text("file/" + file, NavitRegionsModel::AdviceRole).isEmpty() && action("file/" + file).isEmpty());
        }
        QVERIFY(text("file/" + broken, NavitRegionsModel::NameRole).startsWith("Anglesey"));
        QCOMPARE(text("file/" + other, NavitRegionsModel::NameRole), "x.waypack");

        tap(wales);
        QTRY_VERIFY_WITH_TIMEOUT(!m_maps->question().isEmpty(), long_time);
        QVERIFY(m_maps->question()["text"].toString().contains("given you the file"));
        QVERIFY(action(wales).isEmpty() && !text(wales, NavitRegionsModel::AdviceRole).isEmpty());
        m_maps->answer(m_maps->question()["key"].toString(), true);
        QTRY_COMPARE_WITH_TIMEOUT(int(state("gb-wls")), int(MapState::Installed), long_time);
        QCOMPARE(text(wales, NavitRegionsModel::AdviceRole), "You have this map already.");
        QVERIFY(m_model->rowOf("own/gb-wls") > 0);

        QVERIFY(write(path, m_offer->file(MapOffer::wales(), second_build)));
        m_maps->run("lookForFiles");
        QTRY_COMPARE_WITH_TIMEOUT(action(wales), "installFile", long_time);
        QCOMPARE(get(wales, NavitRegionsModel::ActionRole).toMap()["text"].toString(), "Update");
        /* once for each maker */
        tap(wales);
        QTRY_COMPARE_WITH_TIMEOUT(m_manager->region("gb-wls")->installed_build, second_build, long_time);
        QVERIFY(m_maps->question().isEmpty());

        /* there is no place for it while the card with the maps is missing */
        QTRY_COMPARE_WITH_TIMEOUT(MapSettings::read(options.settings_file).maps.size(), 1u, long_time);
        stop();
        QVERIFY(QDir().rename(m_dir->filePath("maps"), m_dir->filePath("maps-away")));
        options.store.may_create_folder = false;
        start(options);
        QTRY_VERIFY_WITH_TIMEOUT(m_manager->hasLookedForFiles() && m_model->rowOf(wales) > 0, long_time);
        QVERIFY(m_manager->isStorageMissing());
        QVERIFY(action(wales).isEmpty() && !m_manager->installFile(path));
        QVERIFY(text(wales, NavitRegionsModel::AdviceRole).contains("put the card with your maps back in"));

        /* it is there, but there is nothing on it */
        QVERIFY(QDir().mkpath(m_dir->filePath("maps")));
        m_manager->lookForFiles(false);
        QTRY_COMPARE_WITH_TIMEOUT(action("problem"), "useEmptyStorage", long_time);
        QCOMPARE(m_model->rowOf("problem"), 0);
        QCOMPARE(m_maps->status(), "The maps are gone");
        QVERIFY(text(wales, NavitRegionsModel::AdviceRole).contains("at the top"));
        QCOMPARE(text("own/gb-wls", NavitRegionsModel::ProblemRole), "This map isn't there any more.");
        tap("problem");
        QTRY_COMPARE_WITH_TIMEOUT(action(wales), "installFile", long_time);
        QCOMPARE(m_model->rowOf("problem"), -1);
        QCOMPARE(m_model->rowOf("own/gb-wls"), -1);
    }

    /** The user knows what he gets there before he says yes */
    void namesMapsThatAreThereAlready() {
        const QString card = m_dir->filePath("card"), on_card = card + "/navit-maps";
        const auto write = [&](const char *region, const char *name) {
            return PackageFolder(region, name, second_build).write(on_card + '/' + region + "/2026120101-car");
        };
        QVERIFY(write("gb-sct", "Scotland") && write("gb-wls", "Wales"));
        MapManagerOptions options = m_offer->options();
        options.settings_file = m_dir->filePath("settings.json");
        options.inner_folder = m_dir->filePath("maps");
        options.drives = [card] {
            return std::vector<StorageDrive>{
                {.folder = card, .name = "CARD", .free = 32'000'000'000, .size = 64'000'000'000}};
        };
        startWithList(options);
        install("gb-wls");
        toggle("place");
        const QString key = "place/" + on_card;
        QTRY_COMPARE_WITH_TIMEOUT(action(key), "moveMaps", long_time);
        QVariantMap question = m_maps->confirmation("moveMaps", on_card);
        QVERIFY(question["warning"].toBool());
        QVERIFY2(question["text"].toString().contains("Scotland, Wales"), qPrintable(question["text"].toString()));
        QCOMPARE(question["details"].toString().count("Checksum: "), 2);

        /* another question was asked after that */
        m_maps->confirmation("remove", "gb-wls");
        m_maps->run("moveMaps", on_card);
        QTRY_VERIFY_WITH_TIMEOUT(!text("place", NavitRegionsModel::ProblemRole).isEmpty(), long_time);
        QVERIFY(text("place", NavitRegionsModel::AdviceRole).contains("Somebody else has put maps there"));
        QCOMPARE(m_manager->folder(), options.inner_folder);

        QTRY_COMPARE_WITH_TIMEOUT(action(key), "moveMaps", long_time);
        m_maps->confirmation("moveMaps", on_card);
        m_maps->run("moveMaps", on_card);
        QTRY_COMPARE_WITH_TIMEOUT(text("place"), "CARD", long_time);
        QCOMPARE(m_manager->region("gb-wls")->installed_build, second_build);
        QVERIFY(m_model->rowOf("own/gb-sct") > 0);
    }

    /** It is named, so that the user knows which one he has to repair */
    void namesAMapThatCannotBeMoved() {
        const auto words = MapsController::describeMove({MapFailure::NotUsable, "gb-wls"}, "Wales");
        QVERIFY(words.advice.contains("Wales") && words.advice.contains("Repair or delete"));
        const auto damaged = MapsController::describeMove({MapFailure::DamagedCopy, "gb-wls"}, "Wales");
        QVERIFY(damaged.text.contains("still where they were") || damaged.advice.contains("still where they were"));
        QVERIFY((damaged.text + damaged.advice).contains("The copy of the map of Wales has errors"));
    }

    /** To another drive, which isn't there one day */
    void movesTheMapsToACard() {
        const QString card = m_dir->filePath("card"), on_card = card + "/navit-maps";
        QVERIFY(QDir().mkpath(card));
        std::atomic<bool> waits = false;
        QSemaphore is_writing, may_go_on;
        MapManagerOptions options = m_offer->options();
        options.settings_file = m_dir->filePath("settings.json");
        options.store.free_space = [] { return qint64(4'000'000'000); };
        options.store.before_write = [&] {
            if (!waits.exchange(false)) return true;
            is_writing.release();
            may_go_on.acquire();
            return true;
        };
        std::atomic<bool> has_card = false;
        /* they use what is above */
        const auto end = qScopeGuard([&] {
            may_go_on.release();
            stop();
        });
        start(options);
        QCOMPARE(m_model->rowOf("place"), -1); /* the folder is from the configuration */

        options.inner_folder = m_dir->filePath("maps");
        options.drives = [&] {
            std::vector<StorageDrive> drives;
            if (has_card)
                drives.push_back({.folder = card, .name = "CARD", .free = 32'000'000'000, .size = 64'000'000'000});
            return drives;
        };
        startWithList(options);
        install("gb-wls");
        QCOMPARE(text("place"), "This device");
        toggle("place");
        QVERIFY(text("place", NavitRegionsModel::MoreRole).contains("Put in a card"));
        QCOMPARE(keys("place"), QStringList("place"));

        has_card = true;
        tap("files");
        const QString key = "place/" + on_card;
        QTRY_COMPARE_WITH_TIMEOUT(action(key), "moveMaps", long_time);
        QVERIFY(text("place", NavitRegionsModel::MoreRole).isEmpty());
        QCOMPARE(text(key, NavitRegionsModel::NameRole), "CARD");
        QCOMPARE(text(key), "32.0 GB are free.");
        const QVariantMap question = m_maps->confirmation("moveMaps", on_card);
        QCOMPARE(question["title"].toString(), "Move the maps to CARD?");
        QCOMPARE(question["key"].toString(), on_card);
        QVERIFY(question["text"].toString().contains("drive meanwhile"));

        waits = true;
        tap(key);
        QVERIFY(is_writing.tryAcquire(1, long_time));
        QCOMPARE(m_model->rowOf("move"), 0);
        QTRY_VERIFY_WITH_TIMEOUT(text("move").startsWith("To: CARD"), long_time);
        QTRY_VERIFY_WITH_TIMEOUT(m_maps->status().startsWith("Moving the maps"), long_time);
        QCOMPARE(keys("place"), QStringList());
        QVERIFY(m_maps->isBusy() && !m_maps->isStatusProblem());
        /* nothing else can change them now */
        toggle("own/gb-wls");
        for (const char *row : {"own/gb-wls", "space", "server"}) QVERIFY2(action(row).isEmpty(), row);
        QVERIFY(moreActions("own/gb-wls").isEmpty());
        QCOMPARE(action("move"), "cancelMove");
        tap("move");
        QVERIFY(action("move").isEmpty() && text("move").contains("cancelled"));
        may_go_on.release();
        QTRY_COMPARE_WITH_TIMEOUT(m_model->rowOf("move"), -1, long_time);
        QCOMPARE(text("place"), "This device");
        QVERIFY(text("place", NavitRegionsModel::ProblemRole).isEmpty() && !m_maps->isStatusProblem());

        tap(key);
        QTRY_COMPARE_WITH_TIMEOUT(text("place"), "CARD", long_time);
        QCOMPARE(action("place/" + options.inner_folder), "moveMaps");
        QCOMPARE(int(state("gb-wls")), int(MapState::Installed));
        QCOMPARE(moreActions("own/gb-wls"), QStringList("remove"));

        /* there is no program that has them open */
        m_manager->setMapsInUse({});
        QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo::exists(options.inner_folder), long_time);

        /* it is full, and nothing is lost */
        waits = false;
        options.store.before_write = [] { return false; };
        stop();
        MapManagerOptions without = options;
        without.store.may_create_folder = false;
        const auto startOnCard = [&](const MapManagerOptions &used) {
            stop();
            m_manager = std::make_unique<MapManager>(on_card, used);
            m_maps = std::make_unique<MapsController>();
            m_maps->setManager(m_manager.get());
            m_model = std::make_unique<NavitRegionsModel>();
            m_model->setMaps(m_maps.get());
            QTRY_VERIFY_WITH_TIMEOUT(m_model->rowOf("own/gb-wls") > 0 && m_manager->hasLookedForFiles(), long_time);
            toggle("place");
        };
        startOnCard(without);
        const QString inner = "place/" + options.inner_folder;
        QTRY_COMPARE_WITH_TIMEOUT(action(inner), "moveMaps", long_time);
        QCOMPARE(text(inner, NavitRegionsModel::NameRole), "This device");
        tap(inner);
        QTRY_VERIFY_WITH_TIMEOUT(!text("place", NavitRegionsModel::ProblemRole).isEmpty(), long_time);
        QVERIFY(text("place", NavitRegionsModel::ProblemRole).contains("still where they were"));
        QCOMPARE(m_maps->status(), "The maps weren't moved");
        m_maps->seen();
        QCOMPARE(m_maps->status(), QString());

        /* and without the card */
        stop();
        QVERIFY(QDir().rename(card, card + "-away"));
        has_card = false;
        startOnCard(without);
        QCOMPARE(m_model->rowOf("problem"), 0);
        QCOMPARE(text("own/gb-wls", NavitRegionsModel::NameRole), "Wales");
        QCOMPARE(text("own/gb-wls", NavitRegionsModel::ProblemRole), "The card with this map is missing.");
        QVERIFY(!get("own/gb-wls", NavitRegionsModel::CanOpenRole).toBool() && action("own/gb-wls").isEmpty());
        QCOMPARE(text("place"), "CARD, it isn't there now");
        QCOMPARE(m_maps->status(), "The card with the maps is missing");
        QCOMPARE(m_maps->confirmation("moveMaps", options.inner_folder)["title"].toString(), "Go on without CARD?");
        QCOMPARE(action(inner), "moveMaps");
        tap(inner);
        QTRY_COMPARE_WITH_TIMEOUT(text("place"), "This device", long_time);
        QTRY_COMPARE_WITH_TIMEOUT(m_model->rowOf("problem"), -1, long_time);
        QCOMPARE(m_model->rowOf("own/gb-wls"), -1);
        QVERIFY(QFileInfo(card + "-away/navit-maps/gb-wls").isDir());
    }

    /** Whatever goes wrong, there are words for it, and usually something to do */
    void everyProblemHasWords() {
        for (int i = 1; i <= int(MapFailure::Unknown); i++) {
            MapProblem problem{MapFailure(i)};
            if (problem.failure == MapFailure::Stopped) continue;
            const auto words = MapsController::describe(problem), list = MapsController::describeList(problem);
            const auto move = MapsController::describeMove(problem);
            QVERIFY2(!move.text.isEmpty() && !move.advice.isEmpty(), qPrintable(QString::number(i)));
            QVERIFY2(!words.text.isEmpty() && !list.text.isEmpty(), qPrintable(QString::number(i)));
            if (problem.failure != MapFailure::Download)
                QVERIFY2(!words.advice.isEmpty(), qPrintable(QString::number(i)));
        }
    }
};

int main(int argc, char **argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    NavitPaths::initEnvironment(QCoreApplication::applicationFilePath()); /* for the plugins */
    TestRegionsModel test;
    return QTest::qExec(&test, argc, argv);
}

#include "testRegionsModel.moc"
