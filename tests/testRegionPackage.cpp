/**
 * @file
 * @brief Reads the folders of map packages: their description, which files can be used, and several of them together
 *
 * `survivesDamage` always reads the same damaged descriptions. To look for more, for example with AddressSanitizer:
 *
 * - `NAVIT_TEST_FUZZ_SECONDS`: how long to go on with other ones
 * - `NAVIT_TEST_FUZZ_SEED`: a number, so that several processes don't do the same
 */

#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <cmath>

#include "NavitMapPlugin.h"
#include "core/installed_maps.h"
#include "core/map_set.h"
#include "core/region_package.h"
#include "core/street_flags.h"
#include "core/vehicle_profile.h"
#include "map_fixture.h"
#include "package_folder.h"

using VectorMap::Kind;

class TestRegionPackage : public QObject {
    Q_OBJECT

    QTemporaryDir m_dir;
    int m_folders = 0;

    QString newFolder() { return m_dir.filePath(QString("package%1").arg(m_folders++)); }
    MapOptions write(const PackageFolder &package) {
        const QString folder = newFolder();
        return package.write(folder) ? MapOptions{.type = "package", .path = folder} : MapOptions{};
    }

    /** A Navit that has a library for routes, unlike the one that is built usually */
    static RegionPackageReader reader() {
        return {.navit = QVersionNumber(0, 6, 0), .valhalla = QVersionNumber(3, 9, 3), .normaliser = 1};
    }
    RegionPackageResult read(const PackageFolder &package) {
        return RegionPackage::open(write(package).path, reader());
    }

    static void ignoreMessage(QtMsgType type, const QString &pattern) {
        QTest::ignoreMessage(type, QRegularExpression(pattern));
    }

    /** What is found in an area, or in the whole world */
    static QStringList names(const std::vector<Map> &maps, const std::optional<CoordRect> &area) {
        QStringList ret;
        MapCursor cursor(maps, {.area = area, .order = 14});
        while (MapItem *item = cursor.next()) ret << item->text(attr_label);
        ret.sort();
        return ret;
    }

   private slots:
    void initTestCase() {
        /* the names are the ones for the language of the user */
        qputenv("LC_ALL", "C");
        QVERIFY(m_dir.isValid() && MapFixture::init());
    }

#pragma region Description

    void readsTheDescription() {
        PackageFolder folder;
        folder.set("parts.2.dataset", qint64{14339399306});
        const MapOptions options = write(folder);
        const RegionPackageResult result = RegionPackage::open(options.path + '/', reader());
        QVERIFY2(result.package, qPrintable(result.error));
        QVERIFY(result.error.isEmpty());
        const RegionPackage &package = *result.package;
        QCOMPARE(package.problem, QString());
        QCOMPARE(package.region, "xx-one");
        QCOMPARE(package.name(), "Testland");
        QCOMPARE(package.build, 2026110101);
        QVERIFY(!package.complete);
        QCOMPARE(package.area.size(), 1u);
        QCOMPARE(package.area[0].size(), 1u);
        QCOMPARE(package.area[0][0].size(), 5u);
        QVERIFY(package.area[0][0][1] == (GeoCoord{.lat = 48, .lng = 12}));
        QCOMPARE(package.attribution.size(), 1u);
        QCOMPARE(package.attribution[0].text, QString::fromUtf8("© OpenStreetMap contributors"));
        QCOMPARE(package.attribution[0].licence, "ODbL-1.0");

        QCOMPARE(package.tiles.path, options.path + "/tiles.pmtiles");
        QCOMPARE(package.tiles.size, folder.tiles.size());
        QVERIFY(package.search);
        QCOMPARE(package.search->path, options.path + "/search.sqlite");
        QCOMPARE(package.search->normaliser, 1);
        QVERIFY(package.routing);
        QCOMPARE(package.routing->path, options.path + "/routing.tar");
        QVERIFY(package.routing->version == (RegionPackage::Version{1, 0}));
        QCOMPARE(package.routing->variant, "car");
        QCOMPARE(package.routing->profiles, QStringList({"car", "truck"}));
        QCOMPARE(package.routing->dataset, 14339399306);
        QVERIFY(!package.routing->joins);
        QCOMPARE(package.routing->engine, QVersionNumber(3, 9, 3));
    }

    void hasANameForEachLanguage() {
        const RegionPackageResult result = read(PackageFolder());
        QVERIFY(result.package);
        const auto name = [&](const QStringList &languages) { return result.package->name(languages); };
        QCOMPARE(name({"de"}), "Land Testland");
        QCOMPARE(name({"de_AT"}), "Land Testland");
        QCOMPARE(name({"pt_BR"}), "Terra");
        QCOMPARE(name({"pt"}), "Testland");
        QCOMPARE(name({"cy_GB", "de"}), "Land Testland");
        QCOMPARE(name({"C"}), "Testland");
        QCOMPARE(name({}), "Testland");
    }

    /** For the words and the postcodes of the search. Something wrong in them is no reason to refuse the map. */
    void knowsLanguagesAndCountries() {
        PackageFolder folder;
        const auto codesOf = [&] {
            const RegionPackageResult result = read(folder);
            return result.package ? result.package->languages + result.package->countries : QStringList{"refused"};
        };
        QCOMPARE(codesOf(), QStringList());
        folder.set("languages", QJsonArray{"en", "pt-BR", "en"}).set("countries", QJsonArray{"GB", "IE"});
        QCOMPARE(codesOf(), (QStringList{"en", "pt-BR", "GB", "IE"}));
        folder.set("languages", QJsonArray{"../en", 3, QString(100, 'a'), "cy", ""}).set("countries", "GB");
        QCOMPARE(codesOf(), QStringList{"cy"});
        folder.set("countries", QJsonArray{"gb", "GBR", "", QJsonArray{"GB"}});
        QCOMPARE(codesOf(), QStringList{"cy"});
        QJsonArray many;
        for (int i = 0; i < 5000; i++) many.append(QString("l%1").arg(i));
        folder.set("languages", many);
        QCOMPARE(codesOf().size(), 50);
    }

    /** For the opening hours. The second one is never used instead of the first one. */
    void knowsTheTimeZone() {
        PackageFolder folder;
        const auto zone = [&] {
            const RegionPackageResult result = read(folder);
            return result.package ? result.package->timezone : QString("refused");
        };
        QCOMPARE(zone(), QString());
        folder.set("timezones", QJsonArray{"Atlantic/Canary", "Europe/Madrid"});
        QCOMPARE(zone(), QString("Atlantic/Canary"));
        folder.set("timezones", QJsonArray{5, "Europe/Madrid"});
        QCOMPARE(zone(), QString());
        folder.set("timezones", QJsonArray{});
        QCOMPARE(zone(), QString());
        folder.set("timezones", "Europe/Madrid");
        QCOMPARE(zone(), QString());
    }

    /** What was added later isn't in the way */
    void readsNewerMinorVersions() {
        PackageFolder folder;
        folder.set("version", "1.1").set("signature_hint", QJsonArray{1, 2});
        folder.set("edge", "complete").set("parts.0.version", "1.7").set("parts.0.colours", 5);
        folder.set("parts.2.joins", true).set("parts.2.profiles", QJsonArray{"car", "hovercraft"});
        QJsonObject other = folder.get("parts.2").toObject();
        other["variant"] = "boats"; /* with nothing else that can be understood */
        other["installed"] = "../../boats.tar";
        folder.set("parts.3", other);
        folder.set("parts.4", QJsonObject{{"part", "voices"}, {"installed", QJsonObject{{"name", "../../secret"}}}});
        const RegionPackageResult result = read(folder);
        QVERIFY2(result.package, qPrintable(result.error));
        QCOMPARE(result.package->problem, QString());
        QVERIFY(result.package->complete);
        QVERIFY(result.package->tiles.version == (RegionPackage::Version{1, 7}));
        QVERIFY(result.package->routing && result.package->routing->joins);
        QCOMPARE(result.package->routing->profiles, QStringList{"car"});
    }

    /** It is split there, no polygon goes over it */
    void readsAnAreaAtTheDateLine() {
        PackageFolder folder;
        QJsonArray polygons;
        for (const double side : {-1, 1}) {
            const QJsonValue polygon = PackageFolder::area(
                {{side * 180, -16}, {side * 178, -16}, {side * 178, -19}, {side * 180, -16}})["coordinates"][0];
            polygons.append(polygon);
        }
        folder.set("area.coordinates", polygons).set("bounds", QJsonArray{178, -19, -178, -16});
        const RegionPackageResult result = read(folder);
        QVERIFY2(result.package, qPrintable(result.error));
        QCOMPARE(result.package->area.size(), 2u);
        QCOMPARE(result.package->area[0][0][0].lng, -180.0);
        QCOMPARE(result.package->area[1][0][0].lng, 180.0);
        /* it isn't far to the other side of the line */
        QCOMPARE(result.package->distanceTo({.lat = -17, .lng = 179}), 0.0);
        QCOMPARE(result.package->distanceTo({.lat = -17, .lng = -179}), 0.0);
        QCOMPARE_LT(result.package->distanceTo({.lat = -15.9, .lng = 180}), 11'200.0);
        QCOMPARE_LT(result.package->distanceTo({.lat = -15.9, .lng = -180}), 11'200.0);
    }

    void refusesOtherDescriptions_data() {
        QTest::addColumn<QString>("field");
        QTest::addColumn<QJsonValue>("value");
        QTest::addColumn<QString>("error");
        const QJsonValue nothing(QJsonValue::Undefined);
        const auto damaged = [](const char *name, const QString &field, const QJsonValue &value, const char *place) {
            QTest::newRow(name) << field << value << QString("Testland: its description is damaged (%1)").arg(place);
        };
        damaged("another format", "format", "something", "format");
        damaged("no version", "version", nothing, "version");
        damaged("number as version", "version", 1.0, "version");
        damaged("version of one number", "version", "1", "version");
        damaged("huge version", "version", "99999999999999999999.0", "version");
        damaged("version before the first one", "version", "0.9", "version");
        damaged("line break after the version", "version", "1.0\n", "version");
        damaged("region with a path", "region", "../gb", "region");
        damaged("long region", "region", QString(41, 'a'), "region");
        damaged("build as text", "build", "2026110101", "build");
        damaged("fraction as build", "build", 2026110101.5, "build");
        damaged("negative build", "build", -2026110101, "build");
        damaged("huge build", "build", 1e300, "build");
        damaged("build without a number", "build", 20261101, "build");
        damaged("no edge", "edge", nothing, "edge");
        damaged("no version of Navit", "min_navit", nothing, "min_navit");
        damaged("strange version of Navit", "min_navit", "new", "min_navit");
        damaged("no area", "area", nothing, "area");
        damaged("another kind of area", "area.type", "Polygon", "area");
        damaged("area without polygons", "area.coordinates", QJsonArray(), "area");
        damaged("area outside of the world", "area.coordinates.0.0.1.0", 190, "area");
        damaged("latitude outside of the world", "area.coordinates.0.0.1.1", -90.5, "area");
        damaged("text in the area", "area.coordinates.0.0.1.1", "48", "area");
        damaged("number instead of a point", "area.coordinates.0.0.1", 48, "area");
        damaged("line instead of a polygon", "area.coordinates.0.0", QJsonArray{QJsonValue(QJsonArray{1, 2})}, "area");
        QJsonArray points;
        for (int i = 0; i < 2001; i++) points.append(QJsonArray{0.05 * i, 0});
        damaged("too many points", "area.coordinates.0.0", points, "area");
        damaged("area that isn't closed", "area.coordinates.0.0.4.0", 11.5, "area");
        damaged("dangerous address", "attribution.0.url", "file:///C:/Windows/calc.exe", "attribution");
        damaged("no text of the attribution", "attribution.0.text", nothing, "attribution");
        damaged("another kind of attribution", "attribution", "OpenStreetMap", "attribution");
        damaged("nobody to name", "attribution", nothing, "attribution");
        damaged("empty attribution", "attribution", QJsonArray(), "attribution");
        damaged("no parts", "parts", nothing, "parts");
        damaged("part without a name", "parts.1.part", nothing, "parts[1].part");
        damaged("number instead of a part", "parts.1", 5, "parts[1]");
        damaged("strange requirement", "parts.1.required", "maybe", "parts[1].required");
        QJsonArray parts;
        for (int i = 0; i < 17; i++) parts.append(QJsonObject{{"part", "other"}});
        damaged("too many parts", "parts", parts, "parts");

        QTest::newRow("no name") << "name" << nothing << "xx-one: its description is damaged (name)";
        QTest::newRow("no English name") << "name.en" << nothing << "xx-one: its description is damaged (name)";
        QTest::newRow("number as name") << "name.de" << QJsonValue(5) << "xx-one: its description is damaged (name)";
        QTest::newRow("several lines") << "name.en" << QJsonValue("A\nB")
                                       << "xx-one: its description is damaged (name)";
        QTest::newRow("long name") << "name.en" << QJsonValue(QString(101, 'a'))
                                   << "xx-one: its description is damaged (name)";

        const QString too_old = "this version of Navit is too old";
        QTest::newRow("major version") << "version" << QJsonValue("2.0") << "Testland: " + too_old;
        QTest::newRow("needs unknown routes")
            << "parts.2" << QJsonValue(QJsonObject{{"part", "routing"}, {"variant", "boats"}, {"required", true}})
            << "Testland, routes: " + too_old;
        QTest::newRow("needs a newer Navit")
            << "min_navit" << QJsonValue("0.6.1") << "Testland: " + too_old + ", 0.6.1 is needed";
        QTest::newRow("needs an unknown part")
            << "parts.1" << QJsonValue(QJsonObject{{"part", "voices"}, {"required", true}})
            << "Testland: " + too_old + " (voices)";

        /* without the tiles there is no map */
        QTest::newRow("major version of the tiles")
            << "parts.0.version" << QJsonValue("2.0") << "Testland, map: " + too_old;
        QTest::newRow("no tiles") << "parts.0" << nothing << "Testland, map: the file is missing";
        QTest::newRow("tiles in another folder")
            << "parts.0.installed.name" << QJsonValue("../tiles.pmtiles")
            << "Testland, map: its description is damaged (parts[0].installed.name)";
        QTest::newRow("tiles without a size") << "parts.0.installed.size" << nothing
                                              << "Testland, map: its description is damaged (parts[0].installed.size)";
        QTest::newRow("tiles that are too big")
            << "parts.0.installed.size" << QJsonValue(65e9)
            << "Testland, map: its description is damaged (parts[0].installed.size)";
        QTest::newRow("wrong size of the tiles")
            << "parts.0.installed.size" << QJsonValue(5) << "Testland, map: the file has the wrong size";
        QTest::newRow("tiles twice") << "parts.1.part" << QJsonValue("tiles")
                                     << "Testland, map: its description is damaged (parts[1].part)";
    }
    void refusesOtherDescriptions() {
        QFETCH(QString, field);
        QFETCH(QJsonValue, value);
        QFETCH(QString, error);
        const RegionPackageResult result = read(PackageFolder().set(field, value));
        QVERIFY(!result.package);
        QCOMPARE(result.error, error);
    }

    void refusesOtherFiles_data() {
        QTest::addColumn<QByteArray>("json");
        QTest::addColumn<bool>("isRead");
        const QByteArray good = QJsonDocument(PackageFolder().manifest).toJson().trimmed();
        const auto with = [&](const QByteArray &value) { return good.chopped(1) + ",\"new\":" + value + '}'; };
        QTest::newRow("empty") << QByteArray() << false;
        QTest::newRow("not JSON") << QByteArray("PMTiles\3") << false;
        QTest::newRow("list") << QByteArray("[]") << false;
        QTest::newRow("truncated") << good.first(good.size() / 2) << false;
        QTest::newRow("not a number") << with("NaN") << false;
        QTest::newRow("infinite number") << with("1e999") << false;
        QTest::newRow("invalid UTF-8") << with("\"\xc3\x28\"") << false;
        QTest::newRow("largest one") << good + QByteArray(1000000 - good.size(), ' ') << true;
        QTest::newRow("too large") << good + QByteArray(1000001 - good.size(), ' ') << false;
        QTest::newRow("as deep as allowed") << with(QByteArray(15, '[') + QByteArray(15, ']')) << true;
        QTest::newRow("too deep") << with(QByteArray(16, '[') + QByteArray(16, ']')) << false;
        QTest::newRow("far too deep") << QByteArray(500000, '[') << false;
        QTest::newRow("brackets in a text") << with("\"\\\"[[[[[[[[[[[[[[[[[[[[\"") << true;
    }
    void refusesOtherFiles() {
        QFETCH(QByteArray, json);
        QFETCH(bool, isRead);
        const QString folder = write(PackageFolder()).path;
        QVERIFY(VectorMap::Archive::writeFile(folder + "/manifest.json", json));
        const RegionPackageResult result = RegionPackage::open(folder, reader());
        QCOMPARE(result.package != nullptr, isRead);
        if (isRead) return;
        /* there is no name that could be shown */
        const QString name = m_dir.path().section('/', -1) + folder.sliced(m_dir.path().size());
        QCOMPARE(result.error, name + ": its description is damaged (manifest.json)");
    }

    /** Each name costs more than other fields, so there must not be too many of them */
    void readsLargeDescriptionsQuickly() {
        const auto open = [&](const char *field, const QJsonObject &values) {
            const QString folder = write(PackageFolder().set(field, values)).path;
            QElapsedTimer time;
            time.start();
            RegionPackage::open(folder, reader());
            return time.elapsed();
        };
        QJsonObject many{{"en", "Testland"}};
        for (int i = 0; i < 40000; i++) many[QString::number(i)] = "x";
        const qint64 others = open("other", many), names = open("name", many);
        QVERIFY2(names < 5 * others + 200, qPrintable(QString("%1 ms and %2 ms").arg(names).arg(others)));
    }

    void refusesOtherFolders() {
        QVERIFY(RegionPackage::open(m_dir.filePath("missing")).error.endsWith("there is no map in this folder"));
        QVERIFY(RegionPackage::open(QString()).package == nullptr);
        const QString folder = newFolder();
        QVERIFY(QDir().mkpath(folder + "/manifest.json"));
        QVERIFY(RegionPackage::open(folder).error.endsWith("there is no map in this folder"));
    }

#pragma endregion
#pragma region Parts

    /** The rest of the package can be used then, and there is one message */
    void disablesOnlyThePart_data() {
        QTest::addColumn<QString>("field");
        QTest::addColumn<QJsonValue>("value");
        QTest::addColumn<QString>("problem");
        const QJsonValue nothing(QJsonValue::Undefined);
        const QString too_old = "this version of Navit is too old";
        const auto damaged = [](int part, const char *field) {
            return QString("its description is damaged (parts[%1].%2)").arg(part).arg(field);
        };
        QTest::newRow("major version of the search") << "parts.1.version" << QJsonValue("2.0") << "search: " + too_old;
        QTest::newRow("search without a version") << "parts.1.version" << nothing << "search: " + damaged(1, "version");
        QTest::newRow("name with a path")
            << "parts.1.installed.name" << QJsonValue("C:\\search.sqlite") << "search: " + damaged(1, "installed.name");
        QTest::newRow("wrong size of the search")
            << "parts.1.installed.size" << QJsonValue(117) << "search: the file has the wrong size";
        QTest::newRow("search without rules")
            << "parts.1.normaliser" << nothing << "search: " + damaged(1, "normaliser");
        QTest::newRow("newer rules") << "parts.1.normaliser" << QJsonValue(2) << "search: " + too_old;

        QTest::newRow("major version of the routes") << "parts.2.version" << QJsonValue("3.1") << "routes: " + too_old;
        QTest::newRow("wrong size of the routes")
            << "parts.2.installed.size" << QJsonValue(1) << "routes: the file has the wrong size";
        QTest::newRow("another engine") << "parts.2.engine" << QJsonValue("graphhopper") << "routes: " + too_old;
        QTest::newRow("strange version of the engine")
            << "parts.2.engine_version" << QJsonValue(3.9) << "routes: " + damaged(2, "engine_version");
        QTest::newRow("no variant") << "parts.2.variant" << nothing << "routes: " + damaged(2, "variant");
        QTest::newRow("no profiles") << "parts.2.profiles" << nothing << "routes: " + damaged(2, "profiles");
        QTest::newRow("strange profiles")
            << "parts.2.profiles" << QJsonValue(QJsonArray{"car", 5}) << "routes: " + damaged(2, "profiles");
        QTest::newRow("strange dataset") << "parts.2.dataset" << QJsonValue(-1) << "routes: " + damaged(2, "dataset");
        QTest::newRow("strange joins") << "parts.2.joins" << QJsonValue("no") << "routes: " + damaged(2, "joins");
    }
    void disablesOnlyThePart() {
        QFETCH(QString, field);
        QFETCH(QJsonValue, value);
        QFETCH(QString, problem);
        PackageFolder folder;
        folder.set(field, value);
        const RegionPackageResult result = read(folder);
        QVERIFY2(result.package, qPrintable(result.error));
        QCOMPARE(result.package->problem, "Testland, " + problem);
        const bool is_search = problem.startsWith("search");
        QCOMPARE(result.package->search.has_value(), !is_search);
        QCOMPARE(result.package->routing.has_value(), is_search);

        /* unless the package makes no sense without it */
        folder.set(is_search ? "parts.1.required" : "parts.2.required", true);
        const RegionPackageResult refused = read(folder);
        QVERIFY(!refused.package);
        QCOMPARE(refused.error, "Testland, " + problem);
    }

    void looksAtTheFiles_data() {
        QTest::addColumn<int>("file");
        QTest::addColumn<QByteArray>("data");
        QTest::addColumn<QString>("problem");
        const PackageFolder folder;
        QTest::newRow("no tiles") << 0 << QByteArray() << "map: the file is missing";
        QTest::newRow("truncated tiles") << 0 << folder.tiles.chopped(1) << "map: the file has the wrong size";
        QTest::newRow("damaged tiles") << 0 << QByteArray(folder.tiles.size(), 'x') << "map: the file is damaged";
        QTest::newRow("no search") << 1 << QByteArray() << "search: the file is missing";
        QTest::newRow("truncated search") << 1 << folder.search.chopped(1) << "search: the file has the wrong size";
        QTest::newRow("damaged search") << 1 << QByteArray(folder.search.size(), 'x') << "search: the file is damaged";
        QTest::newRow("no routes") << 2 << QByteArray() << "routes: the file is missing";
        QTest::newRow("truncated routes") << 2 << folder.routing.chopped(1) << "routes: the file has the wrong size";
        QTest::newRow("another file first")
            << 2 << QByteArray(folder.routing).replace("index.bin", "0/000.gph") << "routes: the file is damaged";
        QTest::newRow("not a tar") << 2 << QByteArray(folder.routing).replace("ustar", "other")
                                   << "routes: the file is damaged";
    }
    void looksAtTheFiles() {
        QFETCH(int, file);
        QFETCH(QByteArray, data);
        QFETCH(QString, problem);
        PackageFolder folder;
        (file == 0 ? folder.tiles : file == 1 ? folder.search : folder.routing) = data;
        const RegionPackageResult result = read(folder);
        QCOMPARE(result.package != nullptr, file != 0);
        QCOMPARE(result.package ? result.package->problem : result.error, "Testland, " + problem);
    }

    void tellsAllProblemsAtOnce() {
        PackageFolder folder;
        folder.search.clear();
        folder.set("parts.2.version", "2.0");
        const RegionPackageResult result = read(folder);
        QVERIFY(result.package && !result.package->search && !result.package->routing);
        QCOMPARE(
            result.package->problem, "Testland, search: the file is missing; routes: this version of Navit is too old");
    }

    /** The manifest has all of them, but only one is installed */
    void findsTheVariantOfTheRoutes() {
        PackageFolder folder;
        QJsonObject all = folder.get("parts.2").toObject();
        all["variant"] = "all";
        all["profiles"] = QJsonArray{"car", "truck", "bicycle", "pedestrian"};
        all["installed"] = QJsonObject{{"name", "routing.tar"}, {"size", folder.routing.size() + 512}};
        folder.set("parts.3", all);
        RegionPackageResult result = read(folder);
        QVERIFY(result.package && result.package->routing);
        QCOMPARE(result.package->routing->variant, "car");

        PackageFolder bigger = folder;
        bigger.routing += QByteArray(512, 'r');
        result = read(bigger);
        QVERIFY(result.package && result.package->routing);
        QCOMPARE(result.package->routing->variant, "all");
        QCOMPARE(result.package->routing->profiles.size(), 4);
        /* the other one doesn't matter then */
        result = read(bigger.set("parts.2.version", "2.0"));
        QVERIFY(result.package && result.package->routing);
        QCOMPARE(result.package->problem, QString());

        /* a route for bicycles would be wrong if it isn't sure that there is data for it */
        for (const int first : {2, 3}) {
            PackageFolder same = folder;
            same.set("parts.3.installed", folder.get("parts.2.installed"));
            const QJsonValue car = same.get("parts.2"), other = same.get("parts.3");
            same.set("parts.2", first == 2 ? car : other).set("parts.3", first == 2 ? other : car);
            result = read(same);
            QVERIFY(result.package && result.package->routing);
            QCOMPARE(result.package->routing->variant, "car");
        }
    }

    /** The streets of the others would be missing, or their routes wrong */
    void knowsItsVehicles() {
        const auto count = [](const RegionPackage::Routing &routing) {
            int ret = 0;
            for (const int flag :
                 {AF_CAR, AF_TRANSPORT_TRUCK, AF_DELIVERY_TRUCK, AF_MOTORCYCLE, AF_MOPED, AF_PUBLIC_BUS, AF_TAXI,
                  AF_BIKE, int(AF_PEDESTRIAN), AF_HORSE, AF_EMERGENCY_VEHICLES})
                ret += routing.isFor(VehicleProfile{.flags = flag});
            return ret;
        };
        RegionPackage::Routing routing;
        QCOMPARE(count(routing), 0);
        routing.profiles = QStringList{"car", "truck"};
        QCOMPARE(count(routing), 3);
        QVERIFY(routing.isFor(VehicleProfile{.flags = AF_DELIVERY_TRUCK}));
        QVERIFY(!routing.isFor(VehicleProfile{.flags = AF_BIKE}));
        routing.profiles = QStringList{"car", "truck", "motorcycle", "moped", "bus", "taxi", "bicycle", "pedestrian"};
        QCOMPARE(count(routing), 9);
        QVERIFY(!routing.isFor(VehicleProfile{.flags = AF_HORSE}));
    }

    /** Who doesn't want routes shouldn't get a message at each start */
    void canBeInstalledWithoutRoutes() {
        PackageFolder folder;
        folder.routing.clear();
        const QString path = newFolder() + "/2026110101-none";
        QVERIFY(folder.write(path));
        const RegionPackageResult result = RegionPackage::open(path, reader());
        QVERIFY(result.package && !result.package->routing);
        QCOMPARE(result.package->problem, QString());

        /* that isn't up to the user if the package needs them */
        QVERIFY(folder.set("parts.2.required", true).write(path));
        const RegionPackageResult refused = RegionPackage::open(path, reader());
        QVERIFY(!refused.package);
        QCOMPARE(refused.error, "Testland, routes: the file is missing");
    }

    void checksTheVersionOfTheLibrary_data() {
        QTest::addColumn<QString>("library");
        QTest::addColumn<QString>("madeBy");
        QTest::addColumn<QString>("oldest");
        QTest::addColumn<QString>("problem");
        const QString too_old = "Testland, routes: this version of Navit is too old", ok;
        QTest::newRow("the same") << "3.9.3" << "3.9.3" << "3.9.0" << ok;
        QTest::newRow("the oldest one") << "3.9.0" << "3.9.3" << "3.9.0" << ok;
        QTest::newRow("without the last number") << "3.9" << "3.9.3" << "3.9.0" << ok;
        QTest::newRow("too old") << "3.8.12" << "3.9.3" << "3.9.0" << too_old;
        QTest::newRow("newer") << "3.11.0" << "3.9.3" << "3.9.0" << ok;
        QTest::newRow("newer major version") << "4.0.0" << "3.9.3" << "3.9.0"
                                             << "Testland, routes: the data is too old for this Navit";
        QTest::newRow("older major version") << "3.9.3" << "4.0.0" << "3.9.0" << too_old;
        QTest::newRow("no library") << QString() << "4.0.0" << "4.0.0" << ok;
    }
    void checksTheVersionOfTheLibrary() {
        QFETCH(QString, library);
        QFETCH(QString, madeBy);
        QFETCH(QString, oldest);
        QFETCH(QString, problem);
        PackageFolder folder;
        folder.set("parts.2.engine_version", madeBy).set("parts.2.engine_min", oldest);
        RegionPackageReader navit = reader();
        navit.valhalla.reset();
        if (!library.isEmpty()) navit.valhalla = QVersionNumber::fromString(library);
        const RegionPackageResult result = RegionPackage::open(write(folder).path, navit);
        QVERIFY(result.package);
        QCOMPARE(result.package->problem, problem);
        QCOMPARE(result.package->routing.has_value(), problem.isEmpty());
    }

    /** The words of the index have to be the ones that Navit looks for */
    void rulesOfTheSearch() {
        const PackageFolder folder;
        const QString path = write(folder).path;
        RegionPackageReader navit = reader();
        navit.normaliser = 2;
        RegionPackageResult result = RegionPackage::open(path, navit);
        QVERIFY(result.package && !result.package->search);
        QCOMPARE(result.package->problem, "Testland, search: the data is too old for this Navit");
        /* A Navit that can't search has no problem with any of them */
        navit.normaliser.reset();
        result = RegionPackage::open(path, navit);
        QVERIFY(result.package && result.package->search);
        QCOMPARE(result.package->problem, "");
    }

    void survivesDamage() {
        const PackageFolder good;
        const QString folder = write(good).path;
        QByteArray json = QJsonDocument(good.manifest).toJson(QJsonDocument::Compact);
        const int seconds = qEnvironmentVariableIntValue("NAVIT_TEST_FUZZ_SECONDS");
        QRandomGenerator random(static_cast<quint32>(qEnvironmentVariableIntValue("NAVIT_TEST_FUZZ_SEED") + 1));
        const auto any = [&](qsizetype size) { return random.bounded(static_cast<int>(std::max<qsizetype>(size, 1))); };
        /* most changes of single bytes only make it unreadable, so there are also values that are allowed in JSON */
        const QList<QByteArray> values{
            "null",
            "true",
            "-1",
            "0",
            "1e308",
            "-0.0",
            "18446744073709551616",
            "9223372036854775807",
            "[]",
            "{}",
            "\"\"",
            "\"\\u0000\"",
            "\"\\ud800\"",
            "\"../../x\"",
            "\"1.1\"",
            "\"tiles\"",
            "\"routing\"",
            "\"search\"",
            "[[[[]]]]",
            "\"" + QByteArray(3000, 'a') + "\"",
            "[" + QByteArray("0,").repeated(3000) + "0]"};
        const auto damage = [&](QByteArray data) {
            for (int i = random.bounded(1, 4); i; i--) {
                const qsizetype place = any(data.size());
                if (random.bounded(3)) {
                    /* from a colon or a comma to the next one */
                    const qsizetype start = data.indexOf(':', place), comma = data.indexOf(',', start);
                    if (start < 0 || comma < 0) continue;
                    data.replace(start + 1, comma - start - 1, values[any(values.size())]);
                    continue;
                }
                switch (random.bounded(5)) {
                    case 0:
                        data[place] = static_cast<char>(random.bounded(256));
                        break;
                    case 1:
                        data.remove(place, random.bounded(1, 40));
                        break;
                    case 2:
                        data.insert(place, data.mid(any(data.size()), 40));
                        break;
                    case 3:
                        data[place] = "0123456789.-+eE\"[]{}:,\\"[random.bounded(23)];
                        break;
                    default:
                        data.truncate(place);
                }
                if (data.isEmpty()) break;
            }
            return data;
        };
        int used = 0, refused = 0;
        QElapsedTimer time;
        time.start();
        for (int i = 0; i < 500 || time.elapsed() < seconds * 1000; i++) {
            const QByteArray data = damage(json);
            QVERIFY(VectorMap::Archive::writeFile(folder + "/manifest.json", data));
            const RegionPackageResult result = RegionPackage::open(folder, reader());
            const auto context = [&] { return data.constData(); };
            if (!result.package) {
                refused++;
                QVERIFY2(!result.error.isEmpty() && !result.error.contains('\n'), context());
                continue;
            }
            used++;
            const RegionPackage &package = *result.package;
            QVERIFY2(!package.region.isEmpty() && !package.name().isEmpty() && package.build > 0, context());
            QVERIFY2(package.tiles.path == folder + "/tiles.pmtiles", context());
            QVERIFY2(package.tiles.size == good.tiles.size(), context());
            QVERIFY2(!package.search || package.search->path == folder + "/search.sqlite", context());
            QVERIFY2(!package.routing || package.routing->path == folder + "/routing.tar", context());
            std::size_t points = 0;
            for (const RegionPackage::Polygon &polygon : package.area) {
                for (const std::vector<GeoCoord> &line : polygon) {
                    points += line.size();
                    for (const GeoCoord &p : line) QVERIFY2(std::abs(p.lng) <= 180 && std::abs(p.lat) <= 90, context());
                }
            }
            QVERIFY2(points >= 4 && points <= 2000, context());
        }
        /* it has to come further than the parser in many cases */
        QCOMPARE_GT(used, 50);
        QCOMPARE_GT(refused, 50);
        if (seconds) qInfo() << used << "packages were used and" << refused << "refused";
    }

    /** Only the squares that touch the area, whichever way */
    void knowsWhereItIsComplete() {
        const auto open = [&](const char *edge, const QJsonArray &polygons) {
            const RegionPackageResult result =
                read(PackageFolder("xx-one", "One", 2026110101, edge).set("area.coordinates", polygons));
            return result.package ? *result.package : RegionPackage();
        };
        const auto ring = [](const std::vector<std::pair<double, double>> &line) {
            return PackageFolder::area(line)["coordinates"][0][0];
        };
        const auto square = [](double west, double south, double east, double north) {
            const Point2i low = *from_geo(projection_mg, {.lat = south, .lng = west}),
                          high = *from_geo(projection_mg, {.lat = north, .lng = east});
            return CoordRect{.left = low.x, .bottom = low.y, .right = high.x, .top = high.y};
        };
        const QJsonValue outline = ring({{10, 40}, {20, 40}, {20, 50}, {10, 50}, {10, 40}}),
                         hole = ring({{14, 44}, {14, 46}, {16, 46}, {16, 44}, {14, 44}}),
                         needle = ring({{30, 40}, {31, 45}, {30, 40.01}, {30, 40}}),
                         east = ring({{179, 40}, {180, 40}, {180, 50}, {179, 40}});
        const QJsonArray area{QJsonArray{outline, hole}, QJsonArray{needle}, QJsonArray{east}};
        const RegionPackage package = open("complete", area);
        QCOMPARE(package.area.size(), 3u);
        QVERIFY(package.isCompleteAt(square(12, 42, 12.1, 42.1)));    /* inside */
        QVERIFY(package.isCompleteAt(square(9.9, 45, 10.1, 45.1)));   /* over the border */
        QVERIFY(package.isCompleteAt(square(9, 39, 10.1, 40.1)));     /* only a corner of the area */
        QVERIFY(package.isCompleteAt(square(0, 0, 100, 80)));         /* the area is inside of it */
        QVERIFY(package.isCompleteAt(square(13.9, 45, 14.1, 45.1)));  /* over the border of the hole */
        QVERIFY(package.isCompleteAt(square(30.4, 42, 30.6, 43)));    /* none of the points is in there */
        QVERIFY(package.isCompleteAt(square(179.9, 41, 180, 42)));    /* at the date line */
        QVERIFY(!package.isCompleteAt(square(15, 45, 15.1, 45.1)));   /* in the hole */
        QVERIFY(!package.isCompleteAt(square(25, 45, 25.1, 45.1)));   /* between two parts */
        QVERIFY(!package.isCompleteAt(square(30.1, 44, 30.2, 44.1))); /* beside a line that isn't straight */
        QVERIFY(!package.isCompleteAt(square(-180, 41, -179.9, 42))); /* on the other side of the date line */
        QVERIFY(!package.isCompleteAt(square(12, 60, 12.1, 60.1)));
        QVERIFY(!open("cut", area).isCompleteAt(square(12, 42, 12.1, 42.1)));
    }

    void knowsHowFarAwayItIs() {
        const auto isAbout = [](double distance, double expected) { return std::abs(distance - expected) < 50; };
        const std::vector<GeoCoord> outline{{50, 10}, {50, 12}, {52, 12}, {52, 10}, {50, 10}},
            hole{{50.5, 10.5}, {50.5, 11.5}, {51.5, 11.5}, {51.5, 10.5}, {50.5, 10.5}};
        RegionPackage package;
        /* it can be anywhere */
        QCOMPARE(package.distanceTo({.lat = 1, .lng = 1}), 0.0);
        package.area = {{outline, hole}};
        QCOMPARE(package.distanceTo({.lat = 50.1, .lng = 11}), 0.0);
        QVERIFY(isAbout(package.distanceToBorder({.lat = 50.1, .lng = 11}), 11'119));
        QVERIFY(isAbout(package.distanceTo({.lat = 49.9, .lng = 11}), 11'119));
        /* a degree to the east is shorter than one to the north */
        QVERIFY(isAbout(package.distanceTo({.lat = 51, .lng = 12.1}), 6'998));
        /* the closest point is a corner */
        QVERIFY(isAbout(package.distanceTo({.lat = 49.9, .lng = 9.9}), 13'228));
        /* in the hole */
        QVERIFY(isAbout(package.distanceTo({.lat = 50.6, .lng = 11}), 11'119));
        QVERIFY(package.distanceTo({.lat = -50, .lng = -170}) > 5'000'000);
    }

#pragma endregion
#pragma region Maps

    void isAMap() {
        const MapOptions options = write(PackageFolder());
        const MapCollection maps = MapCollection::open({options});
        QCOMPARE(maps.all().size(), 1u);
        QCOMPARE(maps.problems(), QStringList());
        const Map &map = maps.all()[0];
        QVERIFY(map.options() == options);
        QVERIFY(map.package());
        QCOMPARE(map.package()->name(), "Testland");
        QCOMPARE(names(maps.maps(), std::nullopt), QStringList{"Testland"});
        QVERIFY(maps.maps(MapUse::Route).empty());
        /* the plugin for that is always there if the plugins are part of the programs */
        const bool can_search = PluginRegistry::instance().find<NavitMapFactory>("package_index") != nullptr;
        QCOMPARE(maps.maps(MapUse::Search).size(), can_search ? 1u : 0u);
        QVERIFY(!Map::open({.type = "pmtiles", .path = options.path + "/tiles.pmtiles"}).package());
        /* the same package stays open */
        QVERIFY(MapCollection::open({options}, maps) == maps);
    }

    /** Only the tiles are open, and also their file is closed with the last map */
    void closesTheFiles() {
        const MapOptions options = write(PackageFolder());
        Map map = Map::open(options);
        QVERIFY(map);
        for (const char *name : {"manifest.json", "search.sqlite"})
            QVERIFY2(QFile::remove(options.path + '/' + name), name);
#ifdef Q_OS_WIN
        QVERIFY(!QFile::remove(options.path + "/tiles.pmtiles"));
        /* also in use if the plugin for the routes is part of the program (NAVIT_STATIC_PLUGINS) */
        QCOMPARE(QFile::remove(options.path + "/routing.tar"), !map.routing());
#else
        QVERIFY(QFile::remove(options.path + "/routing.tar"));
#endif
        std::optional<MapCursor> job(std::in_place, std::vector{map});
        map = {};
        QVERIFY(job->next());
        job.reset();
        QVERIFY(QDir(options.path).removeRecursively());
    }

    void badPackagesDoNotAffectTheOthers() {
        PackageFolder first("xx-one", "One"), second("xx-two", "Two"), third("xx-three", "Three"),
            fourth("xx-4", "Four");
        first.tiles.chop(10);
        second.search.clear();
        third.set("version", "2.0");
        /* the right size and the right beginning, only the reader finds out what is wrong */
        fourth.tiles[8] = '\xff';
        fourth.tiles[15] = '\x7f';
        const std::vector<MapOptions> options{write(first),  write(second),
                                              write(third),  {.type = "package", .path = m_dir.filePath("missing")},
                                              write(fourth), write(PackageFolder("xx-five", "Five"))};
        ignoreMessage(QtCriticalMsg, "Can't open the map .*One, map: the file has the wrong size");
        ignoreMessage(QtCriticalMsg, "Can't use everything of the map .*Two, search: the file is missing");
        ignoreMessage(QtCriticalMsg, "Can't open the map .*Three: this version of Navit is too old");
        ignoreMessage(QtCriticalMsg, "Can't open the map .*missing: there is no map in this folder");
        ignoreMessage(QtCriticalMsg, "Can't open the map .*Four, map: a part of the file is missing");
        const MapCollection maps = MapCollection::open(options);
        QCOMPARE(names(maps.maps(), std::nullopt), QStringList({"Five", "Two"}));
        QCOMPARE(maps.problems().size(), 5);

        /* the user still sees them if something else changes, but the good ones aren't opened again */
        const MapCollection again = MapCollection::open({options[1], options[5]}, maps);
        QVERIFY(again == maps);
        QCOMPARE(again.problems(), QStringList{"Two, search: the file is missing"});
    }

    /** Both packages have the tile in the middle, and each of them one of its own */
    void drawsEachTileOnce_data() {
        QTest::addColumn<QByteArray>("edges");
        QTest::addColumn<int>("difference");
        QTest::addColumn<QStringList>("expected");
        const QStringList own{"A west", "B east"};
        QTest::newRow("two cut ones") << QByteArray("cut cut") << 0 << own + QStringList{"A middle", "B middle"};
        QTest::newRow("the newer one is cut, too")
            << QByteArray("cut cut") << 1 << own + QStringList{"A middle", "B middle"};
        QTest::newRow("only A is complete") << QByteArray("complete cut") << 0 << own + QStringList{"A middle"};
        QTest::newRow("only A is complete, B is newer")
            << QByteArray("complete cut") << 1 << own + QStringList{"A middle"};
        QTest::newRow("only B is complete") << QByteArray("cut complete") << 0 << own + QStringList{"B middle"};
        QTest::newRow("only B is complete, A is newer")
            << QByteArray("cut complete") << -1 << own + QStringList{"B middle"};
        QTest::newRow("B is newer") << QByteArray("complete complete") << 1 << own + QStringList{"B middle"};
        QTest::newRow("A is newer") << QByteArray("complete complete") << -1 << own + QStringList{"A middle"};
        QTest::newRow("from the same build")
            << QByteArray("complete complete") << 0 << own + QStringList{"first middle"};
    }
    void drawsEachTileOnce() {
        QFETCH(QByteArray, edges);
        QFETCH(int, difference);
        QFETCH(QStringList, expected);
        const TileAddress west{14, 8710, 5670}, middle{14, 8711, 5670}, east{14, 8712, 5670};
        const auto package = [&](const char *name, const char *side, const TileAddress &own) {
            const bool is_a = name[0] == 'A';
            PackageFolder ret(
                is_a ? "xx-a" : "xx-b", name, 2026110110 + (is_a ? 0 : difference),
                edges.split(' ')[is_a ? 0 : 1].constData());
            ret.archive.tiles.clear();
            for (const TileAddress &tile : {own, middle}) {
                const QByteArray label = QByteArray(name) + ' ' + (tile == own ? side : "middle");
                ret.archive.tile(tile) =
                    VectorMap::layer({{Kind::Points, {{"type", "poi_fuel"}, {"name", label.constData()}}, {{{9, 9}}}}});
            }
            ret.describeFiles();
            return write(ret);
        };
        const MapOptions a = package("A", "west", west), b = package("B", "east", east);
        CoordRect all = CoordRect::at(VectorMap::toMap(west, {5, 5}));
        all.extend(VectorMap::toMap(east, {50, 50}));
        CoordRect country = all; /* so many tiles that the reader looks for the ones that are there */
        country.extend(VectorMap::toMap({14, 8900, 5800}, {0, 0}));
        for (const std::vector<MapOptions> &options : {std::vector{a, b}, std::vector{b, a}}) {
            const MapCollection maps = MapCollection::open(options);
            QCOMPARE(maps.all().size(), 2u);
            QStringList result = expected;
            result.replaceInStrings("first", options[0] == a ? "A" : "B");
            result.sort();
            QCOMPARE(names(maps.maps(), all), result);
            QCOMPARE(names(maps.maps(), country), result);

            /* what a package has doesn't matter as soon as it is switched off or removed */
            const QStringList only_a{"A middle", "A west"}, only_b{"B east", "B middle"};
            for (Map map : maps.all()) {
                map.setActive(false);
                QCOMPARE(names(maps.maps(), all), map.options() == a ? only_b : only_a);
                map.setActive(true);
                const MapCollection one = MapCollection::open({map.options()}, maps);
                QCOMPARE(names(one.maps(), all), map.options() == a ? only_a : only_b);
            }
            QCOMPARE(names(maps.maps(), all), result);

            /* an item stays an item, also if its tile isn't drawn any more */
            for (const Map &map : maps.all()) {
                MapCursor cursor({map}, {.area = all, .order = 14});
                while (MapItem *item = cursor.next()) {
                    SingleItem again(maps.all(), item->ref());
                    QVERIFY(again);
                    QCOMPARE(again->text(attr_label), item->text(attr_label));
                }
            }
        }
    }

    /** A complete package only promises something about the tiles of its area */
    void drawsWhatACompletePackageDoesNotHave_data() {
        QTest::addColumn<double>("east");
        QTest::addColumn<bool>("isDamaged");
        QTest::addColumn<QByteArray>("edge");
        QTest::addColumn<QStringList>("expected");
        const QStringList both{"Good", "Other"};
        QTest::newRow("in the area") << 12.0 << false << QByteArray("cut") << QStringList{"Other"};
        QTest::newRow("outside, beside a cut one") << 11.2 << false << QByteArray("cut") << both;
        QTest::newRow("outside, beside a complete one")
            << 11.2 << false << QByteArray("complete") << QStringList{"Good"};
        QTest::newRow("damaged") << 12.0 << true << QByteArray("cut") << QStringList{"Good"};
        QTest::newRow("both complete, the newer one is damaged")
            << 12.0 << true << QByteArray("complete") << QStringList{"Good"};
        QTest::newRow("damaged and outside") << 11.2 << true << QByteArray("cut") << QStringList{"Good"};
    }
    void drawsWhatACompletePackageDoesNotHave() {
        QFETCH(double, east);
        QFETCH(bool, isDamaged);
        QFETCH(QByteArray, edge);
        QFETCH(QStringList, expected);
        /* both have the same tile, which is at 11.4 degrees */
        const TileAddress tile{14, 8710, 5670};
        PackageFolder good("xx-good", "Good", 2026110101, edge), other("xx-other", "Other", 2026120101, "complete");
        other.set("area", PackageFolder::area({{11, 48}, {east, 48}, {east, 49}, {11, 49}, {11, 48}}));
        if (isDamaged) other.archive.tile(tile) = "\xff\xff\xff\xff";
        other.describeFiles();
        const std::vector<MapOptions> options{write(good), write(other)};
        if (isDamaged) ignoreMessage(QtCriticalMsg, "tile 14/8710/5670");
        const CoordRect area = CoordRect::at(VectorMap::toMap(tile, {9, 9}));
        QCOMPARE(names(MapCollection::open(options).maps(), area), expected);
    }

    /** A pmtiles file isn't a package, both are drawn */
    void drawsOtherMapsAsWell() {
        const MapOptions package = write(PackageFolder("xx-one", "One", 2026110101, "complete"));
        const MapCollection maps =
            MapCollection::open({package, {.type = "pmtiles", .path = package.path + "/tiles.pmtiles"}});
        const CoordRect area = CoordRect::at(VectorMap::toMap({14, 8710, 5670}, {9, 9}));
        QCOMPARE(names(maps.maps(), area), QStringList({"One", "One"}));
    }

    void usesTheNewestBuildOfARegion() {
        const MapOptions old = write(PackageFolder("xx-one", "Old", 2026110101)),
                         latest = write(PackageFolder("xx-one", "New", 2026120101)),
                         again = write(PackageFolder("xx-one", "Again", 2026120101)),
                         other = write(PackageFolder("xx-two", "Other", 2026110101));
        ignoreMessage(QtWarningMsg, "Old: only the newest one of its maps is used .2026120101");
        ignoreMessage(QtWarningMsg, "Again: only the newest one of its maps is used .2026120101");
        const MapCollection maps = MapCollection::open({old, latest, other, again});
        QCOMPARE(names(maps.maps(), std::nullopt), QStringList({"New", "Other"}));
        QCOMPARE(maps.problems().size(), 2);

        /* the old one is there again if it is needed */
        const MapCollection without = MapCollection::open({old, other}, maps);
        QCOMPARE(names(without.maps(), std::nullopt), QStringList({"Old", "Other"}));
        QCOMPARE(without.problems(), QStringList());

        PackageFolder damaged("xx-one", "Damaged", 2027010101);
        damaged.tiles.clear();
        ignoreMessage(QtCriticalMsg, "Damaged, map: the file is missing");
        QCOMPARE(names(MapCollection::open({old, write(damaged)}).maps(), std::nullopt), QStringList{"Old"});
    }

    /** What is wrong with a build that isn't used would look like a problem of the other one */
    void tellsNoProblemsOfOldBuilds() {
        PackageFolder old("xx-one", "One", 2026110101);
        old.search.clear();
        const std::vector<MapOptions> options{write(old), write(PackageFolder("xx-one", "One", 2026120101))};
        const QStringList problems{"One: only the newest one of its maps is used (2026120101)"};
        MapCollection maps;
        for (int i = 0; i < 2; i++) {
            if (!i) ignoreMessage(QtCriticalMsg, "One, search: the file is missing");
            ignoreMessage(QtWarningMsg, "One: only the newest one of its maps is used");
            maps = MapCollection::open(options, maps);
            QCOMPARE(maps.all().size(), 1u);
            QVERIFY(maps.all()[0].options() == options[1]);
            QCOMPARE(maps.problems(), problems);
        }
    }

    void usesAFolderOnce() {
        const MapOptions package = write(PackageFolder("xx-one", "One"));
        const MapOptions same{.type = "package", .path = package.path + '/'};
        const MapCollection maps = MapCollection::open({package, package, same});
        QCOMPARE(names(maps.maps(), std::nullopt), QStringList{"One"});
        QCOMPARE(maps.problems(), QStringList());
        const MapCollection again = MapCollection::open({same, package}, maps);
        QVERIFY(again == maps);
        QCOMPARE(names(again.maps(), std::nullopt), QStringList{"One"});
    }

    /** The names of the folders are sorted by their age, so the first one would be the wrong one */
    void findsPackagesWithWildcards() {
        const QString maps = newFolder(), one = maps + "/xx-one/", two = maps + "/xx-two/";
        const auto add = [](const QString &folder, const char *region, const char *name, qint64 build) {
            QVERIFY(PackageFolder(region, name, build).write(folder));
        };
        add(one + "2026100101-car", "xx-one", "October", 2026100101);
        add(one + "2026110101-car", "xx-one", "November", 2026110101);
        add(one + "2026120101-car.part", "xx-one", "Not ready", 2026120101);
        add(one + "2026090101-car.old", "xx-one", "September", 2026090101);
        add(two + "2026110101-car", "xx-two", "Two", 2026110101);
        QVERIFY(VectorMap::Archive::writeFile(maps + "/installed.json", "{}"));
        ignoreMessage(QtWarningMsg, "October: only the newest one of its maps is used .2026110101");
        const MapOptions all{.type = "package", .path = maps + "/*/*"};
        MapCollection used = MapCollection::open({all});
        QCOMPARE(names(used.maps(), std::nullopt), QStringList({"November", "Two"}));
        QCOMPARE(used.problems().size(), 1);
        QCOMPARE(used.all()[0].options().path, one + "2026110101-car");

        /* a new build is found, and what stays is still open */
        QVERIFY(QDir(one + "2026100101-car").removeRecursively());
        const Map kept = used.all()[1];
        add(one + "2026120101-car", "xx-one", "December", 2026120101);
        ignoreMessage(QtWarningMsg, "November: only the newest one of its maps is used .2026120101");
        used = MapCollection::open({all}, used);
        QCOMPARE(names(used.maps(), std::nullopt), QStringList({"December", "Two"}));
        QVERIFY(used.all()[1] == kept);

        ignoreMessage(QtCriticalMsg, "there is no map in this folder");
        QVERIFY(MapCollection::open({{.type = "package", .path = maps + "/*.missing"}}).all().empty());
    }

    /** What installed.json says about a region, and which folders of it are used then */
    void opensTheInstalledBuild_data() {
        QTest::addColumn<QJsonValue>("region");
        QTest::addColumn<QStringList>("folders");
        QTest::addColumn<QStringList>("expected");
        const QStringList both{"2026100101-car", "2026110101-car"};
        const auto known = [](const char *active, const QJsonArray &previous = {}, const QJsonArray &garbage = {}) {
            return QJsonValue(QJsonObject{{"active", active}, {"previous", previous}, {"garbage", garbage}});
        };
        const auto wanted = [](const char *active, const char *folder) {
            return QJsonValue(QJsonObject{
                {"active", active},
                {"wanted", QJsonObject{
                               {"build", 2026110101},
                               {"kind", "car"},
                               {"state", "queued"},
                               {"order", 1},
                               {"folder", folder},
                               {"manifest", "https://example.org/manifest.json"},
                               {"size", 100},
                               {"sha256", QString(64, 'a')},
                               {"name", QJsonObject{{"en", "One"}}}}}});
        };
        QTest::newRow("the active one, a newer one isn't ready")
            << known("2026100101-car", {}, {"2026110101-car"}) << both << QStringList{both[0], both[1]};
        QTest::newRow("the last one is only a reserve")
            << known("2026110101-car", {both[0]}) << both << QStringList{both[1], both[0]};
        QTest::newRow("only the last step is missing")
            << wanted("2026100101-car", "2026110101-car") << both << QStringList{both[1], both[0]};
        QTest::newRow("one of the user is newer") << known("2026100101-car") << both << QStringList{both[1], both[0]};
        QTest::newRow("one of the user is older") << known("2026110101-car") << both << QStringList{both[1], both[0]};
        QTest::newRow("the active one is missing")
            << known("2026120101-car", {both[0]}) << both << QStringList{both[1], both[0]};
        QTest::newRow("another name for the same build")
            << known("2026110101-car-r2") << QStringList{"2026110101-car", "2026110101-car-r2"}
            << QStringList{"2026110101-car-r2", "2026110101-car"};
        /* a path isn't a name, so nothing is known */
        QTest::newRow("a path") << known("../xx-two/2026110101-car") << both << both;
        QTest::newRow("nonsense") << QJsonValue(5) << both << both;
    }
    void opensTheInstalledBuild() {
        QFETCH(const QJsonValue, region);
        QFETCH(const QStringList, folders);
        QFETCH(QStringList, expected);
        const QString maps = newFolder(), one = maps + "/xx-one/";
        for (const QString &folder : folders)
            QVERIFY(PackageFolder("xx-one", qPrintable("In " + folder)).write(one + folder));
        QVERIFY(QDir().mkpath(one + "2026120101-car.part") && QDir().mkpath(maps + "/empty"));
        const QByteArray json =
            QJsonDocument(QJsonObject{{"version", 1}, {"regions", QJsonObject{{"xx-one", region}}}}).toJson();
        QVERIFY(VectorMap::Archive::writeFile(maps + "/installed.json", json));
        QStringList found;
        const std::vector<QStringList> all = InstalledMaps::foldersToOpen(maps);
        for (const QStringList &builds : all) found << builds;
        if (all.size() > 1) expected.sort(Qt::CaseInsensitive);
        if (all.size() > 1) std::ranges::reverse(expected);
        for (QString &folder : expected) folder.prepend(one);
        QCOMPARE(found, expected);
        if (all.size() != 1) return;

        for (const QString &path : {maps, maps + "/", maps + "/*/*"}) {
            const MapCollection used = MapCollection::open({{.type = "package", .path = path}});
            QCOMPARE(used.problems(), QStringList());
            QCOMPARE(used.all().size(), 1u);
            QCOMPARE(used.all()[0].options().path, expected.first());
        }
        /* it can be a folder of the user as well, then only this one counts */
        const QString other = expected.last();
        QCOMPARE(MapCollection::open({{.type = "package", .path = other}}).all()[0].options().path, other);

        /* a map that can't be opened any more is replaced by the best one that can */
        if (expected.size() < 2) return;
        QVERIFY(QFile::remove(expected.first() + "/tiles.pmtiles"));
        ignoreMessage(QtCriticalMsg, "Can't open the map .*the file is missing");
        const MapCollection used = MapCollection::open({{.type = "package", .path = maps}});
        QCOMPARE(used.all().size(), 1u);
        QCOMPARE(used.all()[0].options().path, expected[1]);
        QCOMPARE(used.problems().size(), 1);
    }

    /** All maps are still there, whatever happens to the file */
    void survivesADamagedList_data() {
        QTest::addColumn<QByteArray>("json");
        QTest::addColumn<bool>("has_last");
        for (const bool has_last : {false, true}) {
            const char *const more = has_last ? "the last one is good" : "alone";
            QTest::addRow("missing, %s", more) << QByteArray("-") << has_last;
            QTest::addRow("empty, %s", more) << QByteArray() << has_last;
            QTest::addRow("zeros, %s", more) << QByteArray(1000, 0) << has_last;
            QTest::addRow("half, %s", more) << QByteArray("{\"version\": 1, \"regions\": {\"xx-on") << has_last;
            QTest::addRow("deep, %s", more) << QByteArray(100000, '[') << has_last;
            QTest::addRow("no regions, %s", more) << QByteArray("{\"version\": 1}") << has_last;
        }
    }
    void survivesADamagedList() {
        QFETCH(const QByteArray, json);
        QFETCH(const bool, has_last);
        const QString maps = newFolder(), one = maps + "/xx-one/";
        QVERIFY(PackageFolder("xx-one", "October", 2026100101).write(one + "2026100101-car"));
        QVERIFY(PackageFolder("xx-one", "November", 2026110101).write(one + "2026110101-car"));
        const QByteArray last =
            QJsonDocument(
                QJsonObject{
                    {"version", 1},
                    {"regions",
                     QJsonObject{
                         {"xx-one",
                          QJsonObject{{"active", "2026100101-car"}, {"garbage", QJsonArray{"2026110101-car"}}}}}}})
                .toJson();
        if (has_last) QVERIFY(VectorMap::Archive::writeFile(maps + "/installed.json.last", last));
        if (json != "-") QVERIFY(VectorMap::Archive::writeFile(maps + "/installed.json", json));
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("Can't use .*installed.json|only the newest one"));
        const MapCollection used = MapCollection::open({{.type = "package", .path = maps}});
        QCOMPARE(names(used.maps(), std::nullopt), QStringList{has_last ? "October" : "November"});
    }

    void installedListIsReadAsItWasWritten() {
        InstalledMaps maps;
        InstalledRegion &one = maps.regions["xx-one"];
        one = {
            .active = "2026110101-car",
            .previous = {"2026100101-car"},
            .garbage = {"2026090101-all-joined-r12"},
            .wanted =
                WantedMap{
                    .folder = "2026120101-all",
                    .build = 2026120101,
                    .kind = "all",
                    .state = WantedState::Failed,
                    .failure = "no-space",
                    .order = 5,
                    .manifest = QUrl("https://example.org/a%20b/manifest.json"),
                    .manifest_size = 1234,
                    .manifest_sha256 = QByteArray(64, 'a'),
                    .signature = QByteArray(128, 'b'),
                    .key = QByteArray(64, 'c'),
                    .is_accepted = true,
                    .names = {{"en", "One"}, {"de", "Eins"}}},
            .accepted = {QByteArray(64, 'd'), QByteArray(64, 'e'), "Somebody"}};
        maps.regions["xx-two"].wanted = WantedMap{
            .build = 2026120101,
            .kind = "car",
            .manifest = QUrl("https://example.org/manifest.json"),
            .manifest_size = 1,
            .manifest_sha256 = QByteArray(64, 'a'),
            .names = {{"en", "Two"}}};
        const QString folder = newFolder();
        QVERIFY(QDir().mkpath(folder));
        QCOMPARE(int(InstalledMaps::read(folder).condition), int(InstalledMaps::Condition::Missing));
        QVERIFY(VectorMap::Archive::writeFile(folder + "/installed.json", maps.toJson()));
        const InstalledMaps read = InstalledMaps::read(folder);
        QCOMPARE(int(read.condition), int(InstalledMaps::Condition::Good));
        QVERIFY(!read.is_last);
        QVERIFY(read.regions == maps.regions);
        QVERIFY(one.isOwn("2026120101-all") && one.isOwn("2026100101-car") && !one.isOwn("2026010101-car"));

        /* everything of a later version may have another meaning, but the maps should be found */
        QByteArray later = maps.toJson().replace("\"version\": 1", "\"version\": 2");
        QVERIFY(VectorMap::Archive::writeFile(folder + "/installed.json", later));
        QCOMPARE(int(InstalledMaps::read(folder).condition), int(InstalledMaps::Condition::Newer));
        QVERIFY(InstalledMaps::read(folder).regions == maps.regions);
    }

    /** The user can switch off a map although all of its folder is used */
    void leavesOutWhatIsSwitchedOff() {
        const QString maps = newFolder(), one = maps + "/xx-one/2026110101-car", two = maps + "/xx-two/2026110101-car";
        QVERIFY(PackageFolder("xx-one", "One").write(one) && PackageFolder("xx-two", "Two").write(two));
        const auto paths = [](const std::vector<MapOptions> &options) {
            QStringList ret;
            const MapCollection used = MapCollection::open(options);
            for (const Map &map : used.all()) ret << map.options().path;
            return ret;
        };
        const MapOptions all{.type = "package", .path = maps};
        QCOMPARE(paths({all}), (QStringList{one, two}));
        for (const QString &path : {one, maps + "/xx-one/*"}) {
            const MapOptions off{.type = "package", .path = path, .is_off = true};
            QCOMPARE(paths({off, all}), QStringList(two));
            QCOMPARE(paths({all, off}), QStringList(two));
            QCOMPARE(paths({off}), QStringList());
            /* an entry of its own says more than the folder */
            QCOMPARE(paths({off, {.type = "package", .path = one}, all}), (QStringList{one, two}));
        }
    }

    /** What is in a variable, like the name of the user, can look like another one */
    void opensFoldersWithADollar() {
        const QString home = newFolder() + "/us$er";
        QVERIFY(PackageFolder().write(home + "/maps"));
        qputenv("NAVIT_TEST_HOME", home.toUtf8());
        const MapOptions options{.type = "package", .path = "$NAVIT_TEST_HOME/maps"};
        const MapCollection maps = MapCollection::open({options});
        QCOMPARE(maps.problems(), QStringList());
        QCOMPARE(names(maps.maps(), std::nullopt), QStringList{"Testland"});
        QVERIFY(Map::open(options));
        qunsetenv("NAVIT_TEST_HOME");
    }

#pragma endregion
};

QTEST_GUILESS_MAIN(TestRegionPackage)
#include "testRegionPackage.moc"
