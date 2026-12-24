#include <thread>

#include <QTest>

#include "core/found_place.h"
#include "core/search_words.h"
#include "place_index_fixture.h"

using namespace std::chrono_literals;

namespace {

using Type = PlaceIndex::Type;

/** Every row gets the number of its place in the list, beginning with 1 */
void fill(MemoryPlaceIndex &index) {
    index.entries = {
        {.row =
             {.type = Type::Place, .tag = "place=city", .names = {"Cardiff", "Caerdydd"}, .position = {51.48, -3.18}}},
        {.row =
             {.type = Type::Place,
              .tag = "place=suburb",
              .names = {"Castle"},
              .town = "Cardiff",
              .context = {"Cardiff", "Caerdydd"},
              .position = {51.482, -3.181}}},
        {.row =
             {.type = Type::Street,
              .names = {"High Street"},
              .district = "Castle",
              .town = "Cardiff",
              .town_id = 1,
              .context = {"Castle", "Cardiff", "Caerdydd"},
              .position = {51.4805, -3.1795},
              .has_numbers = true},
         .houses =
             {{.number = "12", .position = {51.4801, -3.1791}, .postcode = "CF10 1AA"},
              {.number = "14", .position = {51.4802, -3.1792}, .estimated = true}},
         .towns = {1, 2}},
        {.row =
             {.type = Type::Street,
              .names = {"High Street"},
              .town = "Tenby",
              .context = {"Tenby"},
              .position = {51.672, -4.7}}},
        {.row =
             {.type = Type::Poi,
              .tag = "amenity=fuel",
              .brand = "Shell",
              .street = "High Street",
              .town = "Cardiff",
              .context = {"Cardiff"},
              .position = {51.49, -3.18}},
         .details = {{.key = "opening_hours", .value = "24/7"}, {.key = "fee", .value = "<b>no</b>"}}},
        {.row =
             {.type = Type::Poi, .tag = "amenity=fuel", .names = {"Saint Street Garage"}, .position = {51.5, -3.18}}},
        {.row = {.type = Type::Poi, .tag = "amenity=dentist", .names = {"Pen y Fan Dental"}, .position = {51.7, -3.4}}},
    };
    qint64 id = 0;
    for (MemoryPlaceIndex::Entry &entry : index.entries) entry.row.id = ++id;
    index.postcodes = {
        {"SA11AA", {.name = "SA1 1AA", .position = {51.6, -3.9}, .town = "Swansea"}},
        {"SA11AB", {.name = "SA1 1AB", .position = {51.7, -3.9}, .town = "Swansea"}},
        {"SA101AA", {.name = "SA10 1AA", .position = {51.8, -3.8}, .town = "Neath"}}};
}

QList<qint64> ids(const PlaceIndex::Rows &result) {
    QList<qint64> ret;
    for (const PlaceIndex::Row &row : result.rows) ret += row.id;
    return ret;
}

}  // namespace

/**
 * This checks with an index in memory what the interface needs to have for the search. The index of a package has its
 * own test, see testPackageIndex.cpp.
 */
class TestPlaceIndex : public QObject {
    Q_OBJECT

    MemoryPlaceIndex m_index;

    /** A search as the user types it, with all abbreviations */
    PlaceIndex::Query query(const char *text, bool last_is_open = false) {
        static const SearchWords words = SearchWords::load({}, {}, QStringLiteral(NAVIT_TEST_CONFIG_DIR "/../search"));
        PlaceIndex::Query ret;
        const QStringList typed = normalised_words(QString::fromUtf8(text));
        for (const QString &word : typed)
            ret.words.push_back(words.alternatives(word, last_is_open && &word == &typed.back()));
        return ret;
    }

   private slots:
    void initTestCase() { fill(m_index); }

    void findsWords() {
        const SearchStop stop;
        QCOMPARE(ids(m_index.find(query("CAERDYDD"), stop)), (QList<qint64>{1, 2, 3}));
        QCOMPARE(ids(m_index.find(query("cardiff high st"), stop)), QList<qint64>{3});
        QCOMPARE(ids(m_index.find(query("st"), stop)), (QList<qint64>{3, 4, 6}));
        QCOMPARE(ids(m_index.find(query("hig"), stop)), QList<qint64>());
        QCOMPARE(ids(m_index.find(query("hig", true), stop)), (QList<qint64>{3, 4}));
        /* only the last word may be longer */
        QCOMPARE(ids(m_index.find(query("hig str", true), stop)), QList<qint64>());
        QCOMPARE(ids(m_index.find(query("shell"), stop)), QList<qint64>{5});
        QVERIFY(m_index.find({}, stop).rows.empty());
        PlaceIndex::Query empty_entry = query("cardiff");
        empty_entry.words.emplace_back();
        QVERIFY(m_index.find(empty_entry, stop).rows.empty());
        /* a word that was typed without its spaces, as an alternative */
        PlaceIndex::Query apart = query("penyfan");
        apart.words.back().push_back({"pen y fan"});
        QCOMPARE(ids(m_index.find(apart, stop)), QList<qint64>{7});
        apart.words = {{{"pen y fa"}}};
        QCOMPARE(ids(m_index.find(apart, stop)), QList<qint64>());
        /* only the last one may go on */
        apart.words = {{{"pen y fa", true}}};
        QCOMPARE(ids(m_index.find(apart, stop)), QList<qint64>{7});
        apart.words = {{{"pe y fan", true}}};
        QCOMPARE(ids(m_index.find(apart, stop)), QList<qint64>());
    }

    /** "south" can be "s" on a sign, but that isn't the beginning of "street" */
    void abbreviationsAreWholeWords() {
        MemoryPlaceIndex index;
        qint64 id = 0;
        for (const char *name : {"Bridge Street", "Newport South", "S Dock", "Southgate", "Sth Dock"})
            index.entries.push_back({.row = {.id = ++id, .type = Type::Street, .names = {name}}});
        QCOMPARE(ids(index.find(query("south", true), SearchStop())), (QList<qint64>{2, 3, 4, 5}));
        QCOMPARE(ids(index.find(query("south"), SearchStop())), (QList<qint64>{2, 3, 5}));
        QCOMPARE(ids(index.find(query("s", true), SearchStop())), (QList<qint64>{1, 2, 3, 4, 5}));
    }

    /** From a street that was found to all of its rows, but not to the ones of the other town with this name */
    void townsWithTheSameName() {
        MemoryPlaceIndex index;
        index.entries = {
            {.row = {.id = 1, .type = Type::Place, .tag = "place=city", .names = {"Newport"}}},
            {.row = {.id = 2, .type = Type::Place, .tag = "place=town", .names = {"Newport"}}},
            {.row =
                 {.id = 3,
                  .type = Type::Street,
                  .names = {"Church Street"},
                  .town = "Newport",
                  .town_id = 1,
                  .context = {"Newport"}},
             .towns = {1}},
            {.row =
                 {.id = 4,
                  .type = Type::Street,
                  .names = {"Church Street"},
                  .town = "Newport",
                  .town_id = 2,
                  .context = {"Newport"}},
             .towns = {2}},
            {.row =
                 {.id = 5,
                  .type = Type::Street,
                  .names = {"Church Street"},
                  .district = "Stow Hill",
                  .town = "Newport",
                  .town_id = 1,
                  .context = {"Stow Hill", "Newport"}},
             .towns = {1, 6}}};
        PlaceIndex::Query streets = query("church street newport");
        const PlaceIndex::Rows rows = index.find(streets, SearchStop());
        QCOMPARE(ids(rows), (QList<qint64>{3, 4, 5}));
        FoundPlace found;
        found.ref = {MapId{1}, rows.rows[0].id};
        found.town_row = rows.rows[0].town_id;

        streets = query("church street");
        streets.town = found.town_row;
        QCOMPARE(ids(index.find(streets, SearchStop())), (QList<qint64>{3, 5}));
    }

    void findsOnlySome() {
        const SearchStop stop;
        PlaceIndex::Query streets = query("high street");
        QVERIFY(m_index.find(streets, stop).complete);
        streets.limit = 1;
        QCOMPARE(ids(m_index.find(streets, stop)), QList<qint64>{3});
        QVERIFY(!m_index.find(streets, stop).complete);
        /* around the vehicle if there were too many */
        streets.around = GeoCoord{51.67, -4.7};
        QCOMPARE(ids(m_index.find(streets, stop)), QList<qint64>{4});

        PlaceIndex::Query cardiff = query("cardiff");
        cardiff.type = Type::Street;
        QCOMPARE(ids(m_index.find(cardiff, stop)), QList<qint64>{3});
        /* the search in steps: the streets of a town */
        PlaceIndex::Query in_town = query("h", true);
        in_town.town = 1;
        QCOMPARE(ids(m_index.find(in_town, stop)), QList<qint64>{3});
    }

    void findsWhatIsNear() {
        const SearchStop stop;
        const GeoCoord center{51.48, -3.18};
        const QStringList fuel = {"amenity=fuel"};
        QCOMPARE(ids(m_index.nearest({.center = center, .distance = 5000, .tags = fuel}, stop)), (QList<qint64>{5, 6}));
        QCOMPARE(ids(m_index.nearest({.center = center, .distance = 2000, .tags = fuel}, stop)), QList<qint64>{5});
        const auto first = m_index.nearest({.center = center, .distance = 5000, .tags = fuel, .limit = 1}, stop);
        QCOMPARE(ids(first), QList<qint64>{5});
        QVERIFY(!first.complete);
        QCOMPARE(ids(m_index.nearest({.center = center, .distance = 50'000}, stop)), (QList<qint64>{5, 6, 7}));
        /* the district of an address */
        QCOMPARE(
            ids(m_index.nearest({.center = {51.483, -3.181}, .distance = 1000, .type = Type::Place, .limit = 1}, stop)),
            QList<qint64>{2});
        QVERIFY(m_index.has({"amenity=charging_station", "amenity=dentist"}));
        QVERIFY(!m_index.has({"amenity=charging_station"}));
        QVERIFY(!m_index.has({"place=city"}));
    }

    void findsHousesAndDetails() {
        const SearchStop stop;
        const auto streets = m_index.streetsAround({51.4801, -3.1791}, 15, stop);
        QCOMPARE(ids(streets), QList<qint64>{3});
        const std::vector<qint64> both = {4, 3, 99};
        const auto houses = m_index.houses(both, stop);
        QCOMPARE(houses.size(), 2u);
        QCOMPARE(houses[0].street, 3);
        QCOMPARE(houses[0].number, "12");
        QVERIFY(houses[1].estimated);

        const std::vector<qint64> pois = {5, 6};
        const auto details = m_index.details(pois, stop);
        QCOMPARE(details.size(), 2u);
        QCOMPARE(details[0].poi, 5);
        QCOMPARE(details[0].value, "24/7");
    }

    void findsPostcodes() {
        const SearchStop stop;
        QCOMPARE(m_index.postcode("SA11AA", 6, stop)->name, "SA1 1AA");
        const auto part = m_index.postcode("SA1", 6, stop);
        QCOMPARE(part->name, "SA1");
        QCOMPARE(part->town, "Swansea");
        QCOMPARE(part->position.lat, 51.65);
        QCOMPARE(m_index.postcode("SA1", 7, stop)->town, "Neath");
        QVERIFY(!m_index.postcode("SA11AZ", 6, stop));
    }

    void stops() {
        std::atomic<bool> canceled = false;
        const SearchStop stop(&canceled);
        QVERIFY(!stop.isDue());
        QVERIFY(!stop.within(1h).isDue());
        QVERIFY(stop.within(0ms).isDue());
        QVERIFY(!stop.within(0ms).isCanceled());
        /* a longer limit for a step doesn't replace the one of the search */
        QVERIFY(stop.within(0ms).within(1h).isDue());
        QVERIFY(!SearchStop().isDue());

        int words = 0;
        const auto cancelAtThird = [&](QStringView, int) { canceled = ++words == 3; };
        QVERIFY(!m_index.vocabulary(cancelAtThird, stop));
        QCOMPARE(words, 3);
        QVERIFY(stop.isCanceled());
        QVERIFY(stop.within(1h).isDue());
        const auto rows = m_index.find(query("high street"), stop);
        QVERIFY(rows.rows.empty());
        QVERIFY(!rows.complete);
        QVERIFY(!m_index.failed());
    }

    void listsItsWords() {
        QMap<QString, int> words;
        QVERIFY(m_index.vocabulary([&](QStringView word, int rows) { words[word.toString()] = rows; }, SearchStop()));
        QCOMPARE(words.value("cardiff"), 4);
        QCOMPARE(words.value("caerdydd"), 3);
        QVERIFY(!words.contains("Cardiff"));
    }

    void failsForGood() {
        MemoryPlaceIndex index;
        fill(index);
        std::thread other([&] {
            while (!index.failed()) index.find(query("high street"), SearchStop());
        });
        index.is_broken = true;
        other.join();
        QVERIFY(index.find(query("high street"), SearchStop()).rows.empty());
        QVERIFY(!index.vocabulary([](QStringView, int) {}, SearchStop()));
        QVERIFY(!index.has({"amenity=fuel"}));
    }

    /** What a search makes of the rows */
    void results() {
        const PlaceIndex::Row row = m_index.find(query("cardiff high st"), SearchStop()).rows.at(0);
        const auto result = [&](MapId map) {
            FoundPlace place;
            place.kind = FoundPlace::Kind::House;
            place.ref = {map, row.id};
            place.name = row.names.first();
            place.address.street = row.names.first();
            place.address.town = row.town;
            place.context = row.district + ", " + row.town;
            place.position = row.position;
            place.missing_number = "13";
            return PlaceResults{
                .places = {place}, .category = {}, .corrected_text = {}, .searched = {"Wales"}, .failed = {}};
        };
        QCOMPARE(result(MapId{1}), result(MapId{1}));
        /* the same row in another map is another place */
        QVERIFY(!(result(MapId{1}) == result(MapId{2})));
        QVERIFY(result(MapId{1}).places[0].ref);
        QVERIFY(!FoundPlace().ref);
        QVERIFY(!FoundPlace().distance);
        QVERIFY(!FoundPlace().saved);
        const TextRequest request{.text = "cardiff", .center = {51.48, -3.18}};
        QVERIFY(!request.exact && !request.vehicle && request.saved.isEmpty());
    }
};

QTEST_GUILESS_MAIN(TestPlaceIndex)
#include "testPlaceIndex.moc"
