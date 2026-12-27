#include <algorithm>
#include <atomic>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include "core/map_catalog.h"
#include "core/region_package.h"
#include "core/signature.h"
#include "core/small_download.h"
#include "core/unpacker.h"
#include "published_package.h"
#include "sanitizers.h"

using namespace Publishing;

static constexpr int long_time = 20000 * slower;

/** What a server offers, and whether each file of it is really the one that was meant */
class TestMapCatalog : public QObject {
    Q_OBJECT

    QTemporaryDir m_dir;

    QString path(const char *name) const { return m_dir.filePath(name); }
    static QByteArray read(const QString &name) {
        QFile file(name);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }
    void write(const char *name, const QByteArray &data) const {
        QFile file(path(name));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(data), data.size());
    }
    /** Of the file `packed` */
    UnpackRequest request(const QByteArray &expected) const {
        return {path("packed"), path("file"), expected.size(), sha256(expected)};
    }

    static QJsonObject catalog(const QJsonArray &regions) {
        return {{"format", "waypack-catalog"}, {"version", "1.0"}, {"number", 7}, {"regions", regions}};
    }
    static std::optional<MapCatalog> readCatalog(const QJsonObject &json, QString *error = nullptr) {
        QString message;
        std::optional<MapCatalog> ret =
            MapCatalog::read(QJsonDocument(json).toJson(), QUrl("https://example.org/a/catalog.json"), message);
        if (error) *error = message;
        return ret;
    }

   private slots:
    void initTestCase() { QVERIFY(m_dir.isValid()); }

    void signatures_data() {
        QTest::addColumn<int>("number");
        QTest::addColumn<QByteArray>("message");
        QTest::addColumn<QByteArray>("signature");
        /* RFC 8032, chapter 7.1 */
        QTest::newRow("empty") << 1 << QByteArray()
                               << QByteArray(
                                      "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bac"
                                      "c61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b");
        QTest::newRow("one byte") << 2 << QByteArray::fromHex("72")
                                  << QByteArray(
                                         "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da085ac1e43e159"
                                         "96e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00");
        QTest::newRow("two bytes") << 3 << QByteArray::fromHex("af82")
                                   << QByteArray(
                                          "6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac18ff9b538d16"
                                          "f290ae67f760984dc6594a7c15e9716ed28dc027beceea1ec40a");
    }
    void signatures() {
        QFETCH(const int, number);
        QFETCH(const QByteArray, message);
        QFETCH(QByteArray, signature);
        signature = QByteArray::fromHex(signature);
        const Key key = Key::example(number);
        QCOMPARE(key.sign(message), signature);
        QVERIFY(Signature::fits(message, signature, key.open));

        QVERIFY(!Signature::fits(message + 'x', signature, key.open));
        QVERIFY(!Signature::fits(message, signature, Key::example(number % 3 + 1).open));
        for (const int byte : {0, 31, 32, 63}) {
            QByteArray other = signature;
            other[byte] = static_cast<char>(other[byte] ^ 1);
            QVERIFY(!Signature::fits(message, other, key.open));
        }
        QVERIFY(!Signature::fits(message, signature.chopped(1), key.open));
        QVERIFY(!Signature::fits(message, signature + 'x', key.open));
        QVERIFY(!Signature::fits(message, {}, key.open));
        QVERIFY(!Signature::fits(message, signature, {}));
    }

    /** Everybody has the secret part of these */
    void navitDoesNotKnowTheKeysOfTheTests() {
        const std::vector<QByteArray> &known = Signature::knownKeys();
        for (int i = 1; i <= 3; i++) QCOMPARE(std::ranges::find(known, Key::example(i).open), known.end());
        for (const QByteArray &key : known) QCOMPARE(key.size(), Signature::key_size);
    }

    void unpacks_data() {
        QTest::addColumn<qint64>("size");
        QTest::addColumn<int>("window");
        QTest::newRow("empty") << qint64(0) << 0;
        QTest::newRow("small") << qint64(5) << 0;
        QTest::newRow("exactly a block") << qint64(1024 * 1024) << 0;
        QTest::newRow("several blocks") << qint64(5 * 1024 * 1024 + 3) << 0;
        QTest::newRow("the largest window") << qint64(100000) << 27;
    }
    void unpacks() {
        QFETCH(const qint64, size);
        QFETCH(const int, window);
        QByteArray data(size, Qt::Uninitialized);
        for (qint64 i = 0; i < size; i++) data[i] = static_cast<char>(i * i >> 9);
        write("packed", compress(data, window));
        write("file", "an old one that is longer than nothing");
        qint64 written = 0;
        QCOMPARE(unpack_file(request(data), {.progress = [&](qint64 bytes) { written = bytes; }}), UnpackResult::Done);
        QCOMPARE(read(path("file")), data);
        QCOMPARE(written, size);
    }

    void refusesDamagedFiles_data() {
        QTest::addColumn<QByteArray>("packed");
        QTest::addColumn<QByteArray>("expected");
        const QByteArray data(300000, 'x'), packed = compress(data);
        QTest::newRow("empty") << QByteArray() << data;
        QTest::newRow("something else") << QByteArray(1000, 'y') << data;
        QTest::newRow("only a part") << packed.chopped(1) << data;
        QTest::newRow("something behind it") << packed + 'x' << data;
        QTest::newRow("a second frame") << packed + compress("more") << data;
        QTest::newRow("a frame to skip") << packed + QByteArray::fromHex("502a4d1800000000") << data;
        QTest::newRow("too long") << compress(data + 'x') << data;
        QTest::newRow("too short") << compress(data.chopped(1)) << data;
        QTest::newRow("another content") << compress(QByteArray(300000, 'y')) << data;
        QTest::newRow("a window that is too large") << compress(data, 28) << data;
        QByteArray wrong = compress(QByteArray("a text without any repetitions, 0123456789"));
        wrong[wrong.size() / 2] = static_cast<char>(wrong[wrong.size() / 2] ^ 0x10);
        QTest::newRow("a wrong byte") << wrong << QByteArray("a text without any repetitions, 0123456789");
    }
    void refusesDamagedFiles() {
        QFETCH(const QByteArray, packed);
        QFETCH(const QByteArray, expected);
        write("packed", packed);
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("Can't unpack .*"));
        QCOMPARE(unpack_file(request(expected)), UnpackResult::Damaged);
        QVERIFY(!QFile::exists(path("file")));
    }

    /** 1 GB of nothing in some kB: it stops where the manifest says that it ends */
    void stopsABomb() {
        ZSTD_CCtx *const context = ZSTD_createCCtx();
        const QByteArray nothing(1024 * 1024, 0);
        QByteArray packed(4 * 1024 * 1024, Qt::Uninitialized);
        ZSTD_outBuffer out{packed.data(), static_cast<std::size_t>(packed.size()), 0};
        for (int i = 0; i < 1024; i++) {
            ZSTD_inBuffer in{nothing.constData(), static_cast<std::size_t>(nothing.size()), 0};
            while (in.pos < in.size) ZSTD_compressStream2(context, &out, &in, ZSTD_e_continue);
        }
        ZSTD_inBuffer end{nullptr, 0, 0};
        QCOMPARE(ZSTD_compressStream2(context, &out, &end, ZSTD_e_end), 0u);
        ZSTD_freeCCtx(context);
        packed.truncate(static_cast<qsizetype>(out.pos));
        QVERIFY(packed.size() < 200000);
        write("packed", packed);
        qint64 written = 0;
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("Can't unpack .*"));
        QCOMPARE(
            unpack_file(request(QByteArray(3'000'000, 0)), {.progress = [&](qint64 bytes) { written = bytes; }}),
            UnpackResult::Damaged);
        QVERIFY2(written <= 3'000'000, QByteArray::number(written).constData());
        QVERIFY(!QFile::exists(path("file")));
    }

    void unpackingCanBeStopped() {
        const QByteArray data(20'000'000, 'z');
        write("packed", compress(data));
        std::atomic<bool> stop = false;
        QCOMPARE(
            unpack_file(request(data), {.stop = &stop, .progress = [&](qint64) { stop = true; }}),
            UnpackResult::Stopped);
        QVERIFY(!QFile::exists(path("file")));
        int blocks = 0;
        QCOMPARE(unpack_file(request(data), {.before_write = [&] { return ++blocks < 5; }}), UnpackResult::CantWrite);
        QVERIFY(!QFile::exists(path("file")));
        UnpackRequest other = request(data);
        other.packed = path("nothing");
        QCOMPARE(unpack_file(other), UnpackResult::CantRead);
        other = request(data);
        other.file = path("no/folder");
        QCOMPARE(unpack_file(other), UnpackResult::CantWrite);
    }

    void readsACatalog() {
        const Key key = Key::example(2);
        const Package package;
        QJsonObject entry = package.entry(&key, false);
        entry["parent"] = "yy";
        const std::optional<MapCatalog> read =
            readCatalog(catalog({QJsonObject{{"region", "yy"}, {"name", QJsonObject{{"en", "Group"}}}}, entry}));
        QVERIFY(read);
        QCOMPARE(read->number, 7);
        QCOMPARE(read->regions.size(), 2u);
        QVERIFY(read->region("yy")->isGroup());
        const CatalogRegion &region = *read->region("xx-one");
        QVERIFY(!region.isGroup());
        QCOMPARE(region.parent, "yy");
        QCOMPARE(region.names.at("en"), "Testland");
        QCOMPARE(region.build, 2026110101);
        QCOMPARE(region.west, 11.0);
        QCOMPARE(region.north, 49.0);
        QCOMPARE(region.manifest, QUrl("https://example.org/a/xx-one-2026110101/manifest.json"));
        QCOMPARE(region.manifest_sha256, sha256(package.manifest()));
        QCOMPARE(region.key, key.open.toHex());
        QVERIFY(Signature::fits(package.manifest(), QByteArray::fromHex(region.signature), key.open));
        QVERIFY(region.kind("car")->download > 0);
        QVERIFY(region.kind("car")->installed > 0);
        QVERIFY(!region.kind("all"));
        QVERIFY(!read->region("zz"));
    }

    void refusesCatalogs_data() {
        QTest::addColumn<QByteArray>("json");
        const QJsonObject good = catalog({});
        const auto changed = [&](const char *field, const QJsonValue &value) {
            QJsonObject ret = good;
            ret[QLatin1String(field)] = value;
            return QJsonDocument(ret).toJson();
        };
        QTest::newRow("empty") << QByteArray();
        QTest::newRow("a list") << QByteArray("[]");
        QTest::newRow("another format") << changed("format", "waypack");
        QTest::newRow("no version") << changed("version", QJsonValue::Undefined);
        QTest::newRow("a later version") << changed("version", "2.0");
        QTest::newRow("no number") << changed("number", QJsonValue::Undefined);
        QTest::newRow("a huge number") << changed("number", 1e300);
        QTest::newRow("no whole number") << changed("number", 1.5);
        QTest::newRow("no regions") << changed("regions", 5);
        QTest::newRow("deep") << QByteArray(100000, '[');
        QTest::newRow("too large") << changed("more", QString(MapCatalog::max_size, u'x'));
        QJsonArray many;
        for (int i = 0; i < 5001; i++) many.append(i);
        QTest::newRow("too many regions") << changed("regions", many);
    }
    void refusesCatalogs() {
        QFETCH(const QByteArray, json);
        QString error;
        QVERIFY(!MapCatalog::read(json, QUrl("https://example.org/catalog.json"), error));
        QVERIFY(!error.isEmpty());
    }

    /** A mistake in one region doesn't take away the others */
    void leavesOutWrongRegions_data() {
        QTest::addColumn<QString>("path");
        QTest::addColumn<QJsonValue>("value");
        for (const char *name : {"", "..", "../xx", "C:", "con", "com1", "xx/one", "xx\\one", "XX", "-xx", "xx.old"})
            QTest::newRow(qPrintable(QString("region %1").arg(name))) << "region" << QJsonValue(name);
        QTest::newRow("a number as region") << "region" << QJsonValue(5);
        QTest::newRow("no name") << "name" << QJsonValue(QJsonObject{{"de", "Land"}});
        QTest::newRow("huge build") << "build" << QJsonValue(1e18);
        QTest::newRow("negative build") << "build" << QJsonValue(-2026110101.0);
        QTest::newRow("no kinds") << "kinds" << QJsonValue(QJsonArray());
        QTest::newRow("huge size") << "kinds.0.download" << QJsonValue(1e300);
        QTest::newRow("bounds") << "bounds" << QJsonValue(QJsonArray{0, 0, 400, 1});
        QTest::newRow("bounds, three") << "bounds" << QJsonValue(QJsonArray{0, 0, 1});
        QTest::newRow("no address") << "manifest.url" << QJsonValue("");
        QTest::newRow("a folder") << "manifest.url" << QJsonValue("folder/");
        QTest::newRow("a file here") << "manifest.url" << QJsonValue("file:///etc/passwd");
        QTest::newRow("a query") << "manifest.url" << QJsonValue("manifest.json?id=5");
        QTest::newRow("a password") << "manifest.url" << QJsonValue("https://a:b@example.org/manifest.json");
        QTest::newRow("a large manifest") << "manifest.size" << QJsonValue(1'000'001);
        QTest::newRow("a short hash") << "manifest.sha256" << QJsonValue("abcd");
        QTest::newRow("a short signature") << "manifest.signature" << QJsonValue("abcd");
    }
    void leavesOutWrongRegions() {
        QFETCH(const QString, path);
        QFETCH(const QJsonValue, value);
        /* the same way to change something as in a manifest */
        PackageFolder wrong;
        const Key key = Key::example(1);
        wrong.manifest = Package().entry(&key);
        wrong.set(path, value);
        const Package good(PackageFolder("xx-two"));
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("Catalog: can't use the region .*"));
        const std::optional<MapCatalog> read = readCatalog(catalog({wrong.manifest, good.entry(&key)}));
        QVERIFY(read);
        QCOMPARE(read->regions.size(), 1u);
        QVERIFY(read->region("xx-two"));
    }

    void firstOfTwoRegionsCounts() {
        const Key key = Key::example(1);
        QJsonObject second = Package().entry(&key);
        second["build"] = 2026120101;
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("Catalog: .* twice"));
        const std::optional<MapCatalog> read = readCatalog(catalog({Package().entry(&key), second}));
        QVERIFY(read);
        QCOMPARE(read->region("xx-one")->build, 2026110101);
    }

    void treeHasAnEnd() {
        const auto group = [](const char *id, const char *parent) {
            return QJsonObject{{"region", id}, {"parent", parent}, {"name", QJsonObject{{"en", id}}}};
        };
        const std::optional<MapCatalog> read = readCatalog(
            catalog({group("a", "b"), group("b", "a"), group("c", "c"), group("d", "nothing"), group("e", "d")}));
        QVERIFY(read);
        QCOMPARE(read->regions.size(), 5u);
        for (const auto &[id, region] : read->regions) {
            int levels = 0;
            for (const CatalogRegion *above = &region; above && !above->parent.isEmpty(); levels++) {
                QVERIFY2(levels < 10, qPrintable(id));
                above = read->region(above->parent);
                QVERIFY2(above, qPrintable(id));
            }
        }
        QCOMPARE(read->region("e")->parent, "d");
    }

    void findsRegionsAroundAPlace() {
        const auto entry = [](const char *id, const QJsonArray &bounds) {
            QJsonObject ret = Package(PackageFolder(id)).entry(nullptr);
            ret["bounds"] = bounds;
            return ret;
        };
        QJsonObject group{{"region", "group"}, {"name", QJsonObject{{"en", "All"}}}};
        const std::optional<MapCatalog> read = readCatalog(catalog(
            {group, entry("large", {-10, 40, 20, 60}), entry("exact", {11, 48, 12, 49}),
             entry("pacific", {170, -50, -170, -30})}));
        QVERIFY(read);
        QCOMPARE(read->regions.size(), 4u);
        QCOMPARE(read->regionsAround({48.5, 11.5}), (QStringList{"exact", "large"}));
        QCOMPARE(read->regionsAround({50, 11.5}), QStringList("large"));
        /* on both sides of the date line */
        QCOMPARE(read->regionsAround({-40, 179}), QStringList("pacific"));
        QCOMPARE(read->regionsAround({-40, -179}), QStringList("pacific"));
        QCOMPARE(read->regionsAround({-40, 0}), QStringList());
        QCOMPARE(read->regionsAround({-20, 179}), QStringList());
    }

    /** What has to be loaded for a kind of routes */
    void describesAPackage() {
        Package package;
        PackageContent content = RegionPackage::describe(package.manifest(), "car");
        QVERIFY2(content.package, qPrintable(content.error));
        QCOMPARE(content.files.size(), 3u);
        QStringList names, downloads;
        for (std::size_t i = 0; i < content.files.size(); i++) {
            const PackageFile &file = content.files[i];
            names << file.name;
            downloads << file.download;
            QCOMPARE(file.download_size, package.files[i].second.size());
            QCOMPARE(file.download_sha256, sha256(package.files[i].second));
            QCOMPARE(file.is_packed, i > 0);
        }
        QCOMPARE(names, (QStringList{"tiles.pmtiles", "search.sqlite", "routing.tar"}));
        QCOMPARE(downloads, (QStringList{"tiles.pmtiles", "search.sqlite.zst", "routing-car.tar.zst"}));
        QCOMPARE(content.files[2].size, package.folder.routing.size());
        QCOMPARE(content.files[2].sha256, sha256(package.folder.routing));
        QCOMPARE(content.kinds, (QStringList{"car", "none"}));

        QCOMPARE(RegionPackage::describe(package.manifest(), "none").files.size(), 2u);
        content = RegionPackage::describe(package.manifest(), "all");
        QVERIFY(!content.package);
        QVERIFY(!content.error.isEmpty());

        package.folder.set("maker", "Somebody");
        QCOMPARE(RegionPackage::describe(package.manifest(), "car").package->maker, "Somebody");
    }

    void refusesToInstall_data() {
        QTest::addColumn<QString>("path");
        QTest::addColumn<QJsonValue>("value");
        for (const char *name :
             {"../search.sqlite", "/search.sqlite", "C:\\search.sqlite", "con", "", "manifest.json", "search.sqlite "})
            QTest::newRow(qPrintable(QString("name '%1'").arg(name))) << "parts.1.installed.name" << QJsonValue(name);
        QTest::newRow("name of the download") << "parts.1.download.name" << QJsonValue("../search.sqlite.zst");
        QTest::newRow("huge") << "parts.1.installed.size" << QJsonValue(1e300);
        QTest::newRow("more than 64 GB") << "parts.1.installed.size" << QJsonValue(64e9 + 1);
        QTest::newRow("negative") << "parts.1.download.size" << QJsonValue(-1);
        QTest::newRow("compression") << "parts.1.download.compression" << QJsonValue("xz");
        QTest::newRow("no hash") << "parts.1.installed.sha256" << QJsonValue(QJsonValue::Undefined);
        QTest::newRow("a wrong hash") << "parts.1.download.sha256" << QJsonValue("xyz");
        QTest::newRow("the tiles are too new") << "parts.0.version" << QJsonValue("2.0");
        QTest::newRow("Navit is too old") << "min_navit" << QJsonValue("99.0");
    }
    void refusesToInstall() {
        QFETCH(const QString, path);
        QFETCH(const QJsonValue, value);
        Package package;
        package.folder.set(path, value);
        const PackageContent content = RegionPackage::describe(package.manifest(), "car");
        QVERIFY(!content.package);
        QVERIFY(!content.error.isEmpty());
    }

    void loadsASmallFile() {
        FileServer server;
        server.files["/a"] = "content";
        server.files["/b"] = "";
        SmallDownload download(
            {.first_delay = std::chrono::milliseconds(1),
             .priority = QThread::NormalPriority,
             .allow_local_http = true});
        QSignalSpy spy(&download, &SmallDownload::finished);
        const auto load = [&](const QUrl &url, qint64 max_size) {
            spy.clear();
            download.start(url, max_size);
            if (!QTest::qWaitFor([&] { return !spy.isEmpty(); }, long_time)) return DownloadFailure::None;
            return spy.first().first().value<DownloadFailure>();
        };
        const auto data = [&] { return spy.first().last().toByteArray(); };
        QCOMPARE(load(server.url("/a"), 7), DownloadFailure::None);
        QCOMPARE(data(), "content");
        QCOMPARE(load(server.url("/b"), 7), DownloadFailure::None);
        QCOMPARE(data(), "");
        QCOMPARE(load(server.url("/a"), 6), DownloadFailure::WrongFile);
        QCOMPARE(data(), "");
        QCOMPARE(load(server.url("/c"), 6), DownloadFailure::NotFound);

        server.answers = {{.status = 503}, {.break_after = 3}, {}};
        QCOMPARE(load(server.url("/a"), 7), DownloadFailure::None);
        QCOMPARE(data(), "content");
        server.answers = {{.status = 503}, {.status = 503}, {.status = 503}};
        QCOMPARE(load(server.url("/a"), 7), DownloadFailure::ServerBusy);
        server.answers = {{.status = 302, .headers = {"Location: /b"}}};
        QCOMPARE(load(server.url("/a"), 7), DownloadFailure::None);
        QCOMPARE(data(), "");
        server.answers = {{.status = 302, .headers = {"Location: http://example.org/a"}}};
        QCOMPARE(load(server.url("/a"), 7), DownloadFailure::UnsafeRedirect);
        QCOMPARE(load(QUrl("http://example.org/a"), 7), DownloadFailure::InvalidRequest);
        QCOMPARE(load(QUrl("file:///a"), 7), DownloadFailure::InvalidRequest);

        /* nothing in it is about the user */
        const QMap<QByteArray, QByteArray> &headers = server.requests.last().headers;
        QCOMPARE(
            headers.keys(),
            (QList<QByteArray>{"accept-encoding", "accept-language", "connection", "host", "user-agent"}));
        QCOMPARE(headers["user-agent"], "Mozilla/5.0");
        QCOMPARE(headers["accept-language"], "*");
    }

    void endsWhileItLoads() {
        FileServer server;
        server.data = QByteArray(1000, 'x');
        server.usual.silent_after = 10;
        SmallDownload download({.priority = QThread::NormalPriority, .allow_local_http = true});
        download.start(server.url(), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(!server.requests.isEmpty(), long_time);
    }
};

QTEST_GUILESS_MAIN(TestMapCatalog)
#include "testMapCatalog.moc"
