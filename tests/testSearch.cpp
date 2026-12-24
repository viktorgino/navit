#include <QSemaphore>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <algorithm>
#include <set>

#include "core/geometry.h"
#include "core/house_numbers.h"
#include "core/search_service.h"
#include "map_fixture.h"
#include "recording_map.h"

/** Runs searches one after the other, like the user interface does */
class SearchRecorder {
   public:
    QList<QByteArray> lines;
    std::vector<SearchResult> results;
    explicit SearchRecorder(std::vector<Map> maps) : m_maps(std::move(maps)) {}

    void search(SearchLevel level, const char *text, bool partial) {
        static constexpr const char *names[] = {"country_all", "town_or_district_name", "street_name", "house_number"};
        lines << QByteArray("# ") + names[static_cast<int>(level)] + (partial ? " partial '" : " exact '") + text + "'";
        results.clear();
        SearchRequest request{level, text, partial};
        if (level != SearchLevel::Country) request.parent = m_selected[static_cast<int>(level) - 1];
        search_maps(m_maps, request, [this](SearchResult result) { results.push_back(result); }, [] { return true; });
        for (const SearchResult &result : results) lines << describe(result);
    }
    /** Search in the first result from now on */
    void select() {
        QVERIFY(!results.empty());
        m_selected[static_cast<int>(results[0].level)] = results[0];
    }
    const SearchResult &selected(SearchLevel level) const { return *m_selected[static_cast<int>(level)]; }

   private:
    std::vector<Map> m_maps;
    std::optional<SearchResult> m_selected[4];

    static QByteArray describe(const SearchResult &result) {
        QByteArray ret;
        const auto add = [&](const char *name, const QString &text) {
            if (!text.isEmpty()) ret += QByteArray(ret.isEmpty() ? "" : " ") + name + "=" + text.toUtf8();
        };
        switch (result.level) {
            case SearchLevel::HouseNumber:
                add("house", result.name);
                break;
            case SearchLevel::Street:
                add("street", result.name);
                break;
            case SearchLevel::Town:
                add("town", result.name);
                add("district", result.district);
                add("postal", result.postal);
                break;
            case SearchLevel::Country: {
                const Country *country = find_country(result.item.id_lo);
                add("country", result.name);
                add("iso2", QString::fromLatin1(country->iso2));
                add("iso3", QString::fromLatin1(country->iso3));
                add("car", QString::fromLatin1(country->car));
                break;
            }
        }
        if (result.position)
            ret += QString::asprintf(" %d,%d", result.position->point.x, result.position->point.y).toUtf8();
        return ret;
    }
};

/**
 * A country with a city, a village and some places in between. 0.01 degrees are 1.1 km to the north and 0.7 km to the
 * east. The points are first, a point after a line would belong to it.
 */
static const char *const west_map =
    "10.0000 50.0000 type=town_label_2e5 label=Bigtown town_postal=10115\n"
    "10.0040 50.0000 type=town_label_2e2 label=Farm\n"
    "10.0400 50.0050 type=town_label_2e0 label=Rock\n"
    "10.0002 50.0002 type=house_number house_number=12 street_name=\"City Street\" postal=10117\n"
    "10.0010 50.0002 type=house_number house_number=20 street_name=\"City Street\"\n"
    "10.0012 50.0002 type=house_number house_number=22 postal=10119\n"
    "10.0002 50.0002 type=poi_cafe label=Cafe\n"
    "10.0008 50.0002 type=poi_bank label=Bank house_number=18 street_name=\"City Street\" postal=10118\n"
    "10.0000 50.0300 type=town_label_2e2 label=Hamlet\n"
    "10.0000 50.0700 type=district_label label=Suburb town_name=Bigtown\n"
    "10.0000 50.0750 type=town_label_2e3 label=Nearby town_postal=10500\n"
    "10.0000 50.2000 type=town_label_2e3 label=Village town_postal=36001\n"
    /* the center of Smallville is further away from its boundary than the one of Hill, which is outside */
    "10.2300 50.2300 type=town_label_2e3 label=Smallville town_postal=36002\n"
    "10.1995 50.2020 type=town_label_2e3 label=Hill town_postal=36003\n"
    "10.2510 50.2200 type=district_label label=Outskirts\n"
    /* the next country begins at 10.5 */
    "10.3990 50.2000 type=town_label_2e2 label=Border\n"
    "type=countryindex country_id=276\n"
    "type=street_2_city label=\"City Street\"\n9.9900 50.0001\n10.0100 50.0001\n"
    "type=street_1_land label=\"Long Road\"\n10.0000 50.2005\n10.0600 50.2005\n"
    "type=poly_place1 label=Northside\n9.9950 50.0050\n10.0050 50.0050\n10.0050 50.0100\n9.9950 50.0100\n"
    "type=poly_place3 label=Smallville\n10.2000 50.2000\n10.2500 50.2000\n10.2500 50.2400\n10.2000 50.2400\n"
    "type=poly_place6 label=\"Great County\"\n10.1500 50.1500\n10.3000 50.1500\n10.3000 50.3000\n10.1500 50.3000\n"
    "type=poly_place5 label=Newtown\n10.1000 50.4000\n10.1100 50.4000\n10.1100 50.4100\n10.1000 50.4100\n";
static const char *const east_map =
    "10.5030 50.2000 type=town_label_2e3 label=Easton town_postal=4020\n"
    "type=countryindex country_id=40\n"
    "type=street_1_land label=\"East Road\"\n10.5000 50.2000\n10.6000 50.2000\n";

class TestSearch : public QObject {
    Q_OBJECT

    std::vector<Map> m_maps;
    QTemporaryDir m_dir;
    /** Right at the house with the number 10 */
    const MapCoord hauptstrasse{*from_geo(projection_mg, {48.1006, 11.5021}), projection_mg};

    /** Write a map, it is only needed as long as this test runs */
    Map textMap(const char *name, const char *content) const {
        QFile file(m_dir.filePath(name));
        if (!file.open(QIODevice::WriteOnly) || file.write(content) < 0) return {};
        file.close();
        return MapFixture::open("textfile", file.fileName());
    }

    SearchResult germany() const { return SearchResult::fromCountry(*find_country("DE")); }

   private slots:
    void initTestCase() {
        QVERIFY(MapFixture::init());
        const Map map = MapFixture::open("binfile", "search_test.bin");
        QVERIFY(map);
        m_maps = {map};
    }

    /** The results are the same as the ones of the C code that was used before, except for the rounding of positions */
    void matchesGolden() {
        using enum SearchLevel;
        SearchRecorder recorder(m_maps);
        for (const char *text : {"Ger", "ger", "united", "kingdom", "DE", "CH", "Aland", "nowhere"})
            recorder.search(Country, text, true);
        recorder.search(Country, "Austria", false);
        recorder.select();
        recorder.search(Town, "Alp", true);
        recorder.search(Country, "Germany", false);
        recorder.select();
        for (const char *text : {"Alp", "alphas", "ALT", "\xc3\xb6rt", "ort", "stadt", "x"})
            recorder.search(Town, text, true);
        recorder.search(Town, "Alphastadt", false);
        recorder.select();
        for (const char *text : {"H", "haupt", "hauptstrasse", "markt", "Dorf", "Ring"})
            recorder.search(Street, text, true);
        recorder.search(Street, "Hafenweg", false);
        recorder.select();
        recorder.search(HouseNumber, "", true);
        recorder.search(Street, "Haupt", true);
        recorder.select();
        for (const char *text : {"", "1", "12", "12B", "5", "99"}) recorder.search(HouseNumber, text, true);
        recorder.search(HouseNumber, "1", false);
        MapFixture::compareWithGolden(recorder.lines, "search_golden.txt");

        QCOMPARE(
            format_address(
                {recorder.selected(Country), recorder.selected(Town), recorder.selected(Street), recorder.results[0]}),
            "Hauptstra\u00dfe 1, 80331 Alphastadt, Germany");
    }

    void houseNumbersWithoutDirection_data() {
        QTest::addColumn<QString>("street");
        QTest::addColumn<QStringList>("numbers");
        /* not the ones of Alamo Lane and West Alamo Place, and not the one that has no street */
        QTest::newRow("prefix") << "East Alamo Place" << QStringList{"3", "5"};
        QTest::newRow("suffix") << "Mill Road West" << QStringList{"4", "6"};
        /* not the one of Alte Hauptstra\u00dfe */
        QTest::newRow("other word") << "Hauptstra\u00dfe"
                                    << QStringList{"1", "10", "12a", "12b", "2", "3", "4", "5", "6", "7", "8"};
    }

    /** The addresses often don't have the direction that is part of the name of the street */
    void houseNumbersWithoutDirection() {
        QFETCH(const QString, street);
        QFETCH(const QStringList, numbers);
        using enum SearchLevel;
        SearchRecorder recorder(m_maps);
        recorder.search(Country, "Germany", false);
        recorder.select();
        recorder.search(Town, "Alphastadt", false);
        recorder.select();
        recorder.search(Street, street.toUtf8(), false);
        recorder.select();
        recorder.search(HouseNumber, "", true);
        QStringList found;
        for (const SearchResult &result : recorder.results) found << result.name;
        found.sort();
        QCOMPARE(found, numbers);
    }

    void countries() {
        std::set<int> ids;
        for (const Country &country : ::countries()) {
            QVERIFY2(ids.insert(country.id).second, country.name.data());
            QVERIFY2(find_country(country.id) == &country, country.name.data());
            QVERIFY2(find_country(country.iso2) == &country, country.name.data());
        }
        QVERIFY(ids.size() > 240);
        QVERIFY(!find_country(0));
        QVERIFY(!find_country("xx"));
    }

    void houseNumbers_data() {
        QTest::addColumn<QString>("text");
        QTest::addColumn<int>("increment");
        QTest::addColumn<bool>("ends");
        QTest::addColumn<QStringList>("numbers");
        const auto row = [](const char *text, int increment, bool ends, const QStringList &numbers) {
            QTest::addRow("%s by %d%s", text, increment, ends ? "" : " without ends")
                << text << increment << ends << numbers;
        };
        row("1-4", 1, true, {"1", "2", "3", "4"});
        row("1-7", 2, true, {"1", "3", "5", "7"});
        row("7-1", 2, true, {"1", "3", "5", "7"});
        row("1-7", 2, false, {"3", "5"});
        row("2-4", 2, false, {});
        row("5", 1, true, {"5"});
        row("5-5", 2, true, {"5"});
        row("5", 1, false, {});
        row("12a-16b", 2, true, {"12a", "14", "16b"});
        /* these never came to an end */
        row("1-6", 2, true, {"1", "3", "5", "6"});
        row("12a-12c", 1, true, {"12a", "12c"});
        row("a-b", 1, true, {"a", "b"});
        row("3-", 1, true, {"1", "2", "3"});
    }
    void houseNumbers() {
        QFETCH(QString, text);
        QFETCH(int, increment);
        QFETCH(bool, ends);
        QFETCH(QStringList, numbers);
        const std::optional<HouseNumberRange> range = HouseNumberRange::parse(text, increment, ends);
        QVERIFY(range);
        QCOMPARE(range->numbers(), numbers);
    }

    void houseNumberRangeIsLimited() {
        QVERIFY(!HouseNumberRange::parse("", 1, true));
        QVERIFY(HouseNumberRange::parse("1-999999999", 1, true)->numbers().size() < 20000);
        QVERIFY(HouseNumberRange::parse("1-99999999999999999999", 1, true)->numbers().size() < 20000);
    }

    void houseNumberPositions() {
        const PointList line = {{0, 0}, {100, 0}, {100, 100}};
        const HouseNumberRange up = *HouseNumberRange::parse("1-7", 2, true);
        /* each of the four buildings has a quarter of the line */
        QVERIFY(up.position("1", line) == (Point2i{25, 0}));
        QVERIFY(up.position("3", line) == (Point2i{75, 0}));
        QVERIFY(up.position("5", line) == (Point2i{100, 25}));
        QVERIFY(up.position("7", line) == (Point2i{100, 75}));
        const HouseNumberRange down = *HouseNumberRange::parse("7-1", 2, true);
        QVERIFY(down.position("7", line) == (Point2i{25, 0}));
        QVERIFY(down.position("1", line) == (Point2i{100, 75}));
        /* a single building is in the middle */
        QVERIFY(HouseNumberRange::parse("5", 2, true)->position("5", line) == (Point2i{100, 0}));

        QVERIFY(!up.position("1", {}));
        QVERIFY(up.position("3", PointList{{5, 6}}) == (Point2i{5, 6}));
        /* points at the same place */
        QVERIFY(up.position("3", PointList{{5, 6}, {5, 6}, {5, 6}}) == (Point2i{5, 6}));
        QVERIFY(up.position("1", PointList{{0, 0}, {0, 0}, {80, 0}}) == (Point2i{10, 0}));
    }

    void middleOfLine() {
        QVERIFY(!line_middle({}));
        QVERIFY(line_middle(PointList{{1, 2}}) == (Point2i{1, 2}));
        QVERIFY(line_middle(PointList{{0, 0}, {10, 0}, {10, 30}}) == (Point2i{10, 10}));
        QVERIFY(line_middle(PointList{{3, 3}, {3, 3}}) == (Point2i{3, 3}));
    }

    void insideOfAnArea() {
        /* like an U, without its first point at the end */
        const PointList area = {{0, 0}, {30, 0}, {30, 20}, {20, 20}, {20, 10}, {10, 10}, {10, 20}, {0, 20}};
        for (const Point2i p : {Point2i{5, 15}, {25, 15}, {15, 5}}) QVERIFY(is_inside(area, p));
        for (const Point2i p : {Point2i{15, 15}, {-5, 5}, {35, 5}, {5, 25}, {5, -5}}) QVERIFY(!is_inside(area, p));
        QVERIFY(!is_inside({}, {0, 0}));
    }

    void searchStops() {
        int calls = 0;
        const SearchRequest request{SearchLevel::Town, "", true, germany()};
        int all = 0;
        search_maps(m_maps, request, [&](const SearchResult &) { all++; }, [] { return true; });
        QVERIFY(all > 1);
        int found = 0;
        search_maps(m_maps, request, [&](const SearchResult &) { found++; }, [&] { return ++calls < 2; });
        QCOMPARE(calls, 2);
        QVERIFY(found < all);
    }

    void serviceFindsResults() {
        SearchService service;
        QList<SearchResult> results;
        QThread *thread = nullptr;
        connect(&service, &SearchService::resultsFound, this, [&](const QList<SearchResult> &batch) {
            results << batch;
            thread = QThread::currentThread();
        });
        QSignalSpy finished(&service, &SearchService::finished);
        service.search(m_maps, {SearchLevel::Town, "Alp", true, germany()});
        QVERIFY(service.isRunning());
        QVERIFY(finished.wait());
        QVERIFY(!service.isRunning());
        QCOMPARE(results.size(), 3);
        QCOMPARE(thread, QThread::currentThread());

        /* without results */
        service.search(m_maps, {SearchLevel::Town, "nowhere", true, germany()});
        QVERIFY(finished.wait());
        QCOMPARE(results.size(), 3);
        /* the parent is missing */
        service.search(m_maps, {SearchLevel::Street, "H", true});
        QVERIFY(finished.wait());
        QCOMPARE(results.size(), 3);
    }

    void serviceOnlyReportsTheLastSearch() {
        SearchService service;
        QStringList names;
        connect(&service, &SearchService::resultsFound, this, [&](const QList<SearchResult> &results) {
            for (const SearchResult &result : results) names << result.name;
        });
        QSignalSpy finished(&service, &SearchService::finished);
        for (int i = 0; i < 50; i++) service.search(m_maps, {SearchLevel::Town, "Alp", true, germany()});
        service.search(m_maps, {SearchLevel::Country, "Austria"});
        QVERIFY(finished.wait());
        QCOMPARE(names, QStringList{"Austria"});
        QTest::qWait(50);
        QCOMPARE(finished.size(), 1);

        service.search(m_maps, {SearchLevel::Town, "Alp", true, germany()});
        service.cancel();
        QVERIFY(!service.isRunning());
        QTest::qWait(100);
        QCOMPARE(finished.size(), 1);
        QCOMPARE(names.size(), 1);
    }

    void serviceCanBeDestroyedWhileSearching() {
        for (int i = 0; i < 100; i++) {
            SearchService service;
            service.search(m_maps, {SearchLevel::Town, "", true, germany()});
            if (i % 2) QTest::qWait(1);
        }
    }

    void addresses_data() {
        QTest::addColumn<double>("lat");
        QTest::addColumn<double>("lng");
        QTest::addColumn<QString>("address");
        const auto row = [](const char *name, double lat, double lng, const char *address) {
            QTest::newRow(name) << lat << lng << address;
        };
        row("city", 50.0002, 10.0002, "City Street 12, 10117 Bigtown, Germany");
        /* the code of the town isn't the one of all of its streets */
        row("house without postal code", 50.0002, 10.0010, "City Street 20, Bigtown, Germany");
        row("street", 50.0002, 9.9950, "City Street, Bigtown, Germany");
        row("closer to a farm than to the city", 50.0002, 10.0035, "City Street, Bigtown, Germany");
        row("near a street", 50.0020, 9.9950, "Near City Street, Bigtown, Germany");
        row("boundary of a district", 50.0080, 10.0000, "Northside, Bigtown, Germany");
        row("district knows its town", 50.0710, 10.0000, "Suburb, Bigtown, Germany");
        row("village next to a district", 50.0740, 10.0000, "10500 Nearby, Germany");
        row("in the city, a hamlet is closer than its center", 50.0270, 10.0000, "Bigtown, Germany");
        row("in the hamlet", 50.0295, 10.0000, "Hamlet, Germany");
        row("village", 50.2006, 10.0020, "Long Road, 36001 Village, Germany");
        row("village without a street", 50.1930, 10.0000, "36001 Village, Germany");
        row("rural street", 50.2006, 10.0550, "Long Road, Village, Germany");
        row("rural", 50.2400, 10.0000, "Near Village, Germany");
        row("smallest boundary", 50.2020, 10.2005, "36002 Smallville, Germany");
        row("district outside of the boundary", 50.2200, 10.2490, "36002 Smallville, Germany");
        row("nothing but a boundary", 50.4050, 10.1050, "Newtown, Germany");
        row("outside of the boundary", 50.2020, 10.1996, "Great County, Germany");
        row("boundary without a label", 50.1600, 10.2900, "Great County, Germany");
        row("only the name of a field", 50.0080, 10.0400, "Bigtown, Germany");
        row("next to the other map", 50.2000, 10.4990, "East Road, 4020 Easton, Austria");
        row("nothing", 51.0000, 10.0000, "");
    }

    void addresses() {
        QFETCH(const double, lat);
        QFETCH(const double, lng);
        const Point2i place = *from_geo(projection_mg, {lat, lng});
        QTEST(
            find_address({textMap("west", west_map), textMap("east", east_map)}, place, projection_mg).toString(),
            "address");
    }

    /** What is only in the other map isn't found without it, and nothing else is shown instead */
    void addressAtTheBorderOfTheMap() {
        const std::vector<Map> maps = {textMap("west", west_map)};
        const auto find = [&](double lat, double lng) {
            return find_address(maps, *from_geo(projection_mg, {lat, lng}), projection_mg).toString();
        };
        QCOMPARE(find(50.2000, 10.4990), "Near Border, Germany");
        QCOMPARE(find(50.2000, 10.5450), "");
        /* the map doesn't know its country */
        const std::vector<Map> other = {textMap("other", "10.0 50.0 type=town_label label=Town\n")};
        QCOMPARE(find_address(other, *from_geo(projection_mg, {50, 10}), projection_mg).toString(), "Town");
    }

    /** The surroundings are only read if this is necessary, and only once for several places */
    void addressReadsLittle() {
        const auto log = std::make_shared<RecordingMap::Log>();
        const std::vector<Map> maps = {Map(std::make_shared<RecordingMap>(textMap("west", west_map), log), {})};
        AddressFinder finder(maps);
        int before = 0;
        const auto read = [&](double lat, double lng) {
            finder.find(*from_geo(projection_mg, {lat, lng}), projection_mg);
            return log->count() - std::exchange(before, log->count());
        };
        /* there is no index, everything is read each time. The boundary of the town is known here. */
        const int once = read(50.2020, 10.2005);
        QVERIFY(once > 20);
        QCOMPARE(read(50.0710, 10.0000), once); /* the district knows its town */
        QCOMPARE(read(50.0002, 10.0002), 2 * once);
        QCOMPARE(read(50.0100, 10.0100), once);
        QCOMPARE(read(50.2400, 10.0000), 2 * once);
        QCOMPARE(read(50.2390, 10.0100), once);
        QCOMPARE(read(50.1000, 10.0000), 2 * once);
        QCOMPARE(read(51.0000, 10.0000), 3 * once);
    }

    void addressesOfPois() {
        QStringList addresses;
        search_pois(
            MapCollection({textMap("west", west_map)}),
            {{*from_geo(projection_mg, {50.0002, 10.0002}), projection_mg}, 1000},
            [&](const PoiResult &poi) { addresses << poi.name + ": " + poi.address.toString(); }, [] { return true; });
        QCOMPARE(
            addresses,
            (QStringList{
                "Cafe: City Street 12, 10117 Bigtown, Germany", "Bank: City Street 18, 10118 Bigtown, Germany"}));
    }

    /** All of the map is read by another thread */
    void serviceFindsAddress() {
        const auto log = std::make_shared<RecordingMap::Log>();
        QSemaphore started, go_on;
        std::atomic<bool> is_first = true;
        log->beforeItem = [&] {
            if (!is_first.exchange(false)) return;
            started.release();
            go_on.acquire();
        };
        const std::vector<Map> maps = {Map(std::make_shared<RecordingMap>(m_maps[0], log), {})};
        SearchService service;
        QList<Address> addresses;
        QThread *thread = nullptr;
        connect(&service, &SearchService::addressFound, this, [&](const Address &address) {
            addresses << address;
            thread = QThread::currentThread();
        });
        QSignalSpy finished(&service, &SearchService::finished);
        service.findAddress(maps, hauptstrasse);
        started.acquire(); /* the map is read now, and this thread isn't blocked by it */
        QVERIFY(service.isRunning());
        QVERIFY(addresses.isEmpty());
        go_on.release();
        QVERIFY(finished.wait());
        QCOMPARE(addresses.size(), 1);
        QCOMPARE(addresses[0].toString(), "Hauptstra\u00dfe 10, Altstadt, Alphastadt, Germany");
        QCOMPARE(thread, QThread::currentThread());
        QVERIFY(log->count() > 0);
        QCOMPARE(log->count(QThread::currentThreadId()), 0);

        /* a place without anything has a result, too */
        service.findAddress(maps, {{0, 0}, projection_mg});
        QVERIFY(finished.wait());
        QCOMPARE(addresses.size(), 2);
        QCOMPARE(addresses[1].toString(), "");
    }

    void serviceCancelsAddress() {
        const auto log = std::make_shared<RecordingMap::Log>();
        const std::vector<Map> maps = {Map(std::make_shared<RecordingMap>(m_maps[0], log), {})};
        find_address(maps, {0, 0}, projection_mg);
        const int nothing_found = log->count();

        SearchService service;
        QStringList addresses;
        connect(&service, &SearchService::addressFound, this, [&](const Address &address) {
            addresses << address.toString();
        });
        QSignalSpy finished(&service, &SearchService::finished);
        /* the first search is stopped while it reads the map, the next ones before they begin */
        QSemaphore started, go_on;
        std::atomic<int> items = 0;
        log->beforeItem = [&] {
            if (++items != 5) return;
            started.release();
            go_on.acquire();
        };
        service.findAddress(maps, hauptstrasse);
        started.acquire();
        for (int i = 0; i < 10; i++) service.findAddress(maps, hauptstrasse);
        service.findAddress(maps, {{0, 0}, projection_mg});
        go_on.release();
        QVERIFY(finished.wait());
        QCOMPARE(addresses, QStringList{""});
        QCOMPARE(items, 5 + nothing_found);

        service.findAddress(maps, hauptstrasse);
        service.cancel();
        QVERIFY(!service.isRunning());
        QTest::qWait(50);
        QCOMPARE(addresses.size(), 1);
        QCOMPARE(finished.size(), 1);
    }

    /** Also while it reads the map for the address of a result */
    void serviceCancelsPois() {
        const auto log = std::make_shared<RecordingMap::Log>();
        const MapCollection maps({Map(std::make_shared<RecordingMap>(m_maps[0], log), {})});
        const PoiRequest request{{{1278908, 6116704}, projection_mg}, 5000};
        /* no results, no addresses */
        search_pois(
            maps, {.center = request.center, .distance = request.distance, .limit = 0}, [](const PoiResult &) {},
            [] { return true; });
        const int in_address = log->count() + 5;

        SearchService service;
        QSemaphore started, go_on;
        std::atomic<int> items = 0;
        log->beforeItem = [&] {
            if (++items != in_address) return;
            started.release();
            go_on.acquire();
        };
        QSignalSpy finished(&service, &SearchService::finished), found(&service, &SearchService::poisFound);
        service.searchPois(maps, request);
        started.acquire();
        service.cancel();
        go_on.release();
        /* begins after the other one has ended */
        service.findAddress({}, hauptstrasse);
        QVERIFY(finished.wait());
        QCOMPARE(items, in_address);
        QCOMPARE(found.size(), 0);
    }

    void findsPois() {
        std::vector<PoiResult> all;
        const MapCoord center{{1278908, 6116704}, projection_mg};
        const auto find = [&](const PoiRequest &request) {
            std::vector<PoiResult> ret;
            search_pois(
                MapCollection(m_maps), request, [&](PoiResult result) { ret.push_back(std::move(result)); },
                [] { return true; });
            return ret;
        };
        all = find({center, 5000});
        QVERIFY(all.size() >= 2);
        QVERIFY(std::ranges::is_sorted(all, {}, &PoiResult::distance));
        for (const PoiResult &poi : all) {
            QVERIFY(poi.type.isPoi());
            QVERIFY(!poi.name.isEmpty());
            QCOMPARE(poi.distance, static_cast<int>(map_distance(center.pro, center.point, poi.position.point)));
        }

        const std::vector<PoiResult> closest = find({.center = center, .distance = 5000, .limit = 1});
        QCOMPARE(closest.size(), size_t(1));
        QCOMPARE(closest[0].name, all[0].name);
        for (const PoiResult &poi : find({.center = center, .distance = 5000, .type = all[0].type}))
            QVERIFY(poi.type == all[0].type);
        QVERIFY(find({.center = center, .distance = 5000, .type = ItemType(type_none)}).empty());
        QVERIFY(find({center, all[0].distance - 1.0}).empty());

        SearchService service;
        QSignalSpy finished(&service, &SearchService::finished);
        size_t count = 0;
        connect(&service, &SearchService::poisFound, this, [&](const QList<PoiResult> &pois) { count += pois.size(); });
        service.searchPois(MapCollection(m_maps), {center, 5000});
        QVERIFY(finished.wait());
        QCOMPARE(count, all.size());
    }
};

QTEST_GUILESS_MAIN(TestSearch)
#include "testSearch.moc"
