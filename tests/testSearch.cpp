#include <QSemaphore>
#include <QSignalSpy>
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

class TestSearch : public QObject {
    Q_OBJECT

    std::vector<Map> m_maps;
    /** Right at the house with the number 10 */
    const MapCoord hauptstrasse{*from_geo(projection_mg, {48.1006, 11.5021}), projection_mg};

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
        QCOMPARE(addresses[0].toString(), "Hauptstra\u00dfe 10, Altstadt, Alphastadt");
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

    void findsPois() {
        std::vector<PoiResult> all;
        const MapCoord center{{1278908, 6116704}, projection_mg};
        const auto find = [&](const PoiRequest &request) {
            std::vector<PoiResult> ret;
            search_pois(
                m_maps, request, [&](PoiResult result) { ret.push_back(std::move(result)); }, [] { return true; });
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
        service.searchPois(m_maps, {center, 5000});
        QVERIFY(finished.wait());
        QCOMPARE(count, all.size());
    }
};

QTEST_GUILESS_MAIN(TestSearch)
#include "testSearch.moc"
