/**
 * @file
 * @brief The search for an address step by step in the maps with an index: find_step() and TextSearch::findStep()
 *
 * All places are invented, or are so well known that everybody knows where they are.
 */

#include <QTest>

#include "core/place_questions.h"
#include "core/plugin_registry.h"
#include "core/step_search.h"
#include "core/text_search.h"
#include "indexed_package.h"

namespace {

using Type = PlaceIndex::Type;

constexpr GeoCoord harbour{51.5, -3.2};

/** @return A position in meters from the harbour */
GeoCoord at(double east, double north = 0) {
    return {.lat = harbour.lat + north / 111'195, .lng = harbour.lng + east / 69'200};
}

/** @brief A map with an index in memory */
struct Region {
    std::shared_ptr<MemoryPlaceIndex> index = std::make_shared<MemoryPlaceIndex>();
    QString name;
    /** In meters from the harbour to the east */
    double from = -20'000, to = 20'000;

    qint64 town(PlaceIndex::Row row) {
        row.type = Type::Place;
        if (row.tag.isEmpty()) row.tag = QStringLiteral("place=town");
        if (row.country.isEmpty()) row.country = QStringLiteral("GB");
        return index->add(std::move(row)).row.id;
    }
    void street(qint64 town, const QStringList &names, GeoCoord middle, const QStringList &houses = {}) {
        const PlaceIndex::Row place = index->entries[static_cast<std::size_t>(town - 1)].row;
        MemoryPlaceIndex::Entry &entry = index->add(
            {.type = Type::Street,
             .names = names,
             .town = place.names.front(),
             .town_id = town,
             .country = place.country,
             .context = place.names,
             .position = middle,
             .has_numbers = !houses.empty()});
        entry.towns = {town};
        for (const QString &number : houses)
            entry.houses.push_back(
                {.number = number, .position = {middle.lat, middle.lng + 0.0001 * double(entry.houses.size())}});
    }
    Map map() const { return IndexedPackage::of(index, {{at(from, -20'000), at(to, 20'000)}}, name); }
};

struct Found {
    QStringList names;
    std::vector<SearchResult> results;
    StepSummary summary;

    const SearchResult &operator[](std::size_t i) const { return results.at(i); }
};

}  // namespace

class TestStepSearch : public QObject {
    Q_OBJECT

    TextSearch m_search;

    Found find(
        const std::vector<Map> &maps, SearchLevel level, const QString &text, const SearchResult &parent,
        const GeoCoord &center = harbour) {
        Found ret;
        const std::atomic<bool> canceled = false;
        ret.summary = m_search.findStep(
            maps, {.level = level, .text = text, .parent = parent, .center = center},
            [&](const SearchResult &result) {
                ret.names += result.displayName();
                ret.results.push_back(result);
            },
            [] { return true; }, canceled);
        return ret;
    }
    Found towns(
        const std::vector<Map> &maps, const QString &text, const char *country = "GB",
        const GeoCoord &center = harbour) {
        return find(maps, SearchLevel::Town, text, SearchResult::fromCountry(*find_country(country)), center);
    }

   private slots:
    void initTestCase() { QVERIFY(PluginRegistry::instance().add("map_binfile")); }

    void townStreetHouse() {
        Region region{.name = "Sampleland"};
        const qint64 town = region.town({.names = {"Sampletown"}, .county = "Westshire", .position = harbour});
        const qint64 other = region.town({.names = {"Otherton"}, .position = at(9000)});
        region.street(town, {"High Street"}, at(100), {"1", "2", "12", "12a", "120"});
        region.street(town, {"Station Road"}, at(400));
        region.street(other, {"High Street"}, at(9000), {"7"});
        const std::vector<Map> maps{region.map()};

        const Found found = towns(maps, "sam");
        QCOMPARE(found.names, QStringList{"Sampletown"});
        QCOMPARE(found.summary, StepSummary());
        QCOMPARE(found[0].municipality, "Westshire");
        QCOMPARE(found[0].item.map, maps[0].id());
        QVERIFY(found[0].place && found[0].position);
        QVERIFY(meters_between(to_geo(found[0].position->pro, found[0].position->point), harbour) < 5);

        /* only the one in the town */
        const Found streets = find(maps, SearchLevel::Street, "high", found[0]);
        QCOMPARE(streets.names, QStringList{"High Street"});
        QCOMPARE(find(maps, SearchLevel::Street, "s", found[0]).names, (QStringList{"Station Road", "High Street"}));
        QCOMPARE(find(maps, SearchLevel::Street, "", found[0]).names, QStringList());

        /* all numbers, and what was typed is the first one */
        QCOMPARE(
            find(maps, SearchLevel::HouseNumber, "", streets[0]).names, (QStringList{"1", "2", "12", "12a", "120"}));
        const Found houses = find(maps, SearchLevel::HouseNumber, "12", streets[0]);
        QCOMPARE(houses.names, (QStringList{"12", "12a", "120"}));
        QVERIFY(houses.summary.is_complete && houses[0].position);
        QCOMPARE(format_address({found[0], streets[0], houses[0]}), "High Street 12, Sampletown, Westshire");
        QCOMPARE(find(maps, SearchLevel::HouseNumber, "13", streets[0]).names, QStringList());
    }

    /** What isn't in an address is no town: people don't live in a field */
    void kindsOfPlaces() {
        Region region{.name = "Sampleland"};
        for (const char *tag : {"city", "town", "village", "hamlet", "suburb", "farm", "locality", "islet", "square"})
            region.town(
                {.tag = "place=" + QString(tag),
                 .names = {"Sample " + QString(tag)},
                 .position = at(3000. * double(region.index->entries.size()))});
        QStringList names = towns({region.map()}, "sample").names;
        names.sort();
        QCOMPARE(
            names, (QStringList{"Sample city", "Sample hamlet", "Sample suburb", "Sample town", "Sample village"}));
    }

    void otherNamesAndSpellings_data() {
        QTest::addColumn<QString>("text");
        QTest::addColumn<QString>("name");
        QTest::addColumn<QString>("corrected");
        QTest::newRow("beginning") << "card" << "Cardiff" << "";
        QTest::newRow("other language") << "caerdydd" << "Caerdydd" << "";
        QTest::newRow("typing error") << "cardif" << "Cardiff" << "";
        QTest::newRow("another one") << "carddiff" << "Cardiff" << "cardiff";
        QTest::newRow("abbreviated") << "st mellons" << "Saint Mellons" << "";
        QTest::newRow("in one word") << "bridge end" << "Bridgend" << "";
        QTest::newRow("second word") << "mellons" << "Saint Mellons" << "";
        QTest::newRow("with its county") << "newport gwent" << "Newport" << "";
        QTest::newRow("without accents") << "zurich" << "Zürich" << "";
        QTest::newRow("nothing") << "xylophone" << "" << "";
    }
    void otherNamesAndSpellings() {
        QFETCH(QString, text);
        QFETCH(QString, name);
        QFETCH(QString, corrected);
        Region region{.name = "Sampleland"};
        region.town({.names = {"Cardiff", "Caerdydd"}, .position = harbour});
        region.town({.names = {"Newport"}, .context = {"Gwent"}, .position = at(5000)});
        region.town({.names = {"Newport"}, .context = {"Dyfed"}, .position = at(15'000)});
        region.town({.names = {"Saint Mellons"}, .position = at(9000)});
        region.town({.names = {"Bridgend"}, .position = at(12'000)});
        region.town({.names = {QStringLiteral("Zürich")}, .position = at(14'000)});
        const Found found = towns({region.map()}, text);
        QCOMPARE(found.names, name.isEmpty() ? QStringList() : QStringList{name});
        QCOMPARE(found.summary.corrected_text, corrected);
    }

    void onlyTheCountry() {
        Region region{.name = "Sampleland"};
        region.town({.names = {"Newport"}, .country = "GB", .position = harbour});
        region.town({.names = {"Newport News"}, .country = "US", .position = at(5000)});
        QCOMPARE(towns({region.map()}, "newport").names, QStringList{"Newport"});
        QCOMPARE(towns({region.map()}, "newport", "US").names, QStringList{"Newport News"});
        QCOMPARE(towns({region.map()}, "newport", "DE").names, QStringList());
    }

    /** At a border both maps have the town, each one with the streets on its side */
    void severalPackages() {
        Region west{.name = "Westland", .to = 0}, east{.name = "Eastland", .from = 0};
        const qint64 far = west.town({.names = {"Farton"}, .position = at(-9000)});
        const qint64 town_west = west.town({.names = {"Borderton"}, .position = at(-50), .osm = 44});
        east.town({.names = {"Borders"}, .position = at(9000)});
        const qint64 town_east = east.town({.names = {"Borderton"}, .position = at(-50), .osm = 44});
        west.street(far, {"High Street"}, at(-9000));
        west.street(town_west, {"High Street"}, at(0), {"1", "2"});
        west.street(town_west, {"West Street"}, at(-300));
        east.street(town_east, {"High Street"}, at(0), {"2", "3"});
        east.street(town_east, {"East Street"}, at(300));
        for (const std::vector<Map> &maps :
             {std::vector<Map>{west.map(), east.map()}, std::vector<Map>{east.map(), west.map()}}) {
            const Found found = towns(maps, "borderton");
            QCOMPARE(found.names, QStringList{"Borderton"});
            QStringList streets = find(maps, SearchLevel::Street, "st", found[0]).names;
            streets.sort();
            QCOMPARE(streets, (QStringList{"East Street", "High Street", "West Street"}));
            const Found high = find(maps, SearchLevel::Street, "high st", found[0]);
            QCOMPARE(high.names, QStringList{"High Street"});
            QCOMPARE(find(maps, SearchLevel::HouseNumber, "", high[0]).names, (QStringList{"1", "2", "3"}));
        }
        QStringList names = towns({west.map(), east.map()}, "border").names;
        names.sort();
        QCOMPARE(names, (QStringList{"Borders", "Borderton"}));
    }

    /** The pieces of a street are one result, but another village has another street */
    void piecesOfAStreet() {
        Region region{.name = "Sampleland"};
        const qint64 town = region.town({.names = {"Sampletown"}, .position = harbour});
        region.street(town, {"Long Road"}, at(0), {"1"});
        region.street(town, {"Long Road"}, at(600), {"2"});
        region.street(town, {"Long Road"}, at(6000), {"1"});
        region.index->entries.back().row.district = "Upper Village";
        const std::vector<Map> maps{region.map()};
        const Found streets = find(maps, SearchLevel::Street, "long", towns(maps, "sampletown")[0]);
        QCOMPARE(streets.names, (QStringList{"Long Road (Sampletown)", "Long Road (Upper Village)"}));
        QCOMPARE(find(maps, SearchLevel::HouseNumber, "", streets[0]).names, (QStringList{"1", "2"}));
        /* its address says where it is */
        QCOMPARE(format_address({streets[0]}), "Long Road");
        QCOMPARE(format_address({streets[1]}), "Long Road, Upper Village");
    }

    /** A map without an index has the same towns, but only the ones outside of the package are shown */
    void besideAnotherMap() {
        const Map binfile = Map::open({.type = "binfile", .path = NAVIT_TEST_DATA_DIR "/search_test.bin"});
        QVERIFY(binfile);
        const Found alone = towns({binfile}, "alp", "DE");
        QVERIFY(!alone.names.isEmpty() && !alone[0].place && alone[0].position);
        const GeoCoord place = to_geo(alone[0].position->pro, alone[0].position->point);

        const auto index = std::make_shared<MemoryPlaceIndex>();
        index->add(
            {.type = Type::Place, .tag = "place=town", .names = {"Alphastadt"}, .country = "DE", .position = place});
        const auto area = [&](double from, double to) {
            return std::vector<std::pair<GeoCoord, GeoCoord>>{
                {{place.lat + from, place.lng + from}, {place.lat + to, place.lng + to}}};
        };
        const Found covered = towns({IndexedPackage::of(index, area(-1, 1)), binfile}, "alp", "DE");
        QCOMPARE(covered.names, QStringList{"Alphastadt"});
        QVERIFY(covered[0].place);

        const std::vector<Map> beside{IndexedPackage::of(index, area(2, 3)), binfile};
        const Found both = towns(beside, "alp", "DE");
        QVERIFY(both.names.size() > 1 && both[0].place);
        const auto others = std::ranges::find_if(both.results, [](const SearchResult &one) { return !one.place; });
        QVERIFY(others != both.results.end());
        /* its streets are in the same map */
        QVERIFY(std::ranges::all_of(find(beside, SearchLevel::Street, "a", *others).results, [&](const auto &street) {
            return !street.place && street.item.map == binfile.id();
        }));

        /* if the package can't be read, the other map has to be enough */
        index->is_broken = true;
        const Found broken = towns({IndexedPackage::of(index, area(-1, 1)), binfile}, "alp", "DE");
        QCOMPARE(broken.names, alone.names);
        QCOMPARE(broken.summary.failed, QStringList{"Testland"});
    }

    /** Nobody looks through all streets of a large city, but the ones with exactly the name have to be there */
    void tooMany() {
        Region region{.name = "Sampleland"};
        const qint64 town = region.town({.names = {"Sampletown"}, .position = harbour});
        for (int i = 0; i < 1500; i++) region.street(town, {QStringLiteral("Road %1").arg(i)}, at(i * 10, 500));
        const std::vector<Map> maps{region.map()};
        const Found found = find(maps, SearchLevel::Street, "road", towns(maps, "sampletown")[0]);
        QCOMPARE(found.names.size(), 200);
        QVERIFY(!found.summary.is_complete);
        const Found exact = find(maps, SearchLevel::Street, "road 1499 ", towns(maps, "sampletown")[0]);
        QCOMPARE(exact.names, QStringList{"Road 1499"});
        QVERIFY(exact.summary.is_complete);
    }

    void canceled() {
        Region region{.name = "Sampleland"};
        region.town({.names = {"Sampletown"}, .position = harbour});
        const std::atomic<bool> canceled = true;
        const SearchResult country = SearchResult::fromCountry(*find_country("GB"));
        bool has_found = false;
        m_search.findStep(
            std::vector<Map>{region.map()}, {.level = SearchLevel::Town, .text = "sam", .parent = country},
            [&](const SearchResult &) { has_found = true; }, [] { return false; }, canceled);
        QVERIFY(!has_found);
    }
};

QTEST_GUILESS_MAIN(TestStepSearch)
#include "testStepSearch.moc"
