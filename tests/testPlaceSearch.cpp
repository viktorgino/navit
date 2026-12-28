#include <array>
#include <functional>
#include <set>

#include <QTest>

#include "core/clock.h"
#include "core/place_questions.h"
#include "core/place_search.h"
#include "place_index_fixture.h"

using namespace std::chrono_literals;

namespace {

using Type = PlaceIndex::Type;
using Kind = FoundPlace::Kind;

constexpr GeoCoord harbour{51.5, -3.2};

/** @return A position in kilometers from the middle of the largest town */
GeoCoord at(double east, double north) {
    return {.lat = harbour.lat + north / 111.195, .lng = harbour.lng + east / 69.2};
}

/** In the form `<Name> <number> | <context>` */
QString describe(const FoundPlace &place) {
    QString ret = place.name;
    if (place.kind == Kind::House) ret += u' ' + place.address.house_number;
    if (!place.context.isEmpty()) ret += QStringLiteral(" | ") + place.context;
    return ret;
}
QStringList describe(const PlaceResults &results, std::size_t count = 1000) {
    QStringList ret;
    for (const FoundPlace &place : results.places) {
        if (std::cmp_less(ret.size(), count)) ret += describe(place);
    }
    return ret;
}

/** @brief An invented region. The rows are in the order of their importance, as in a real index. */
struct Region {
    MemoryPlaceIndex index;

    struct Town {
        qint64 id;
        QStringList names;
        QString county;
        QString district = {};
    };

    Town town(const QString &tag, const QStringList &names, GeoCoord position, const QString &county) {
        const auto &entry = index.add(
            {.type = Type::Place,
             .tag = QStringLiteral("place=") + tag,
             .names = names,
             .county = county,
             .country = QStringLiteral("GB"),
             .context = {county},
             .position = position});
        return {entry.row.id, names, county};
    }
    Town district(const Town &town, const QString &name, GeoCoord position) {
        index.add(
            {.type = Type::Place,
             .tag = QStringLiteral("place=suburb"),
             .names = {name},
             .town = town.names.first(),
             .town_id = town.id,
             .context = town.names,
             .position = position});
        Town ret = town;
        ret.district = name;
        return ret;
    }
    static PlaceIndex::Row in(const Town &town, Type type, const QStringList &names, GeoCoord position) {
        PlaceIndex::Row ret{
            .type = type,
            .names = names,
            .district = town.district,
            .town = town.names.first(),
            .town_id = town.id,
            .county = town.county,
            .country = QStringLiteral("GB"),
            .context = town.names + QStringList{town.county},
            .position = position};
        if (!town.district.isEmpty()) ret.context += town.district;
        return ret;
    }
    void street(
        const Town &town, const QStringList &names, GeoCoord position, std::vector<PlaceIndex::House> houses = {}) {
        auto row = in(town, Type::Street, names, position);
        row.has_numbers = !houses.empty();
        index.add(std::move(row)).houses = std::move(houses);
    }
    void poi(
        const Town &town, const QString &tag, const QStringList &names, GeoCoord position, const QString &brand = {}) {
        auto row = in(town, Type::Poi, names, position);
        row.tag = tag;
        row.brand = brand;
        index.add(std::move(row));
    }

    Region() {
        const Town port = town("city", {"Westport", "Porth Gorllewin"}, harbour, "Westshire");
        const Town mill = town("town", {"Millford"}, at(40, 10), "Eastshire");
        const Town end = town("town", {"Ridgend"}, at(-30, 5), "Westshire");
        const Town near_ashby = town("village", {"Ashby"}, at(10, 10), "Westshire");
        const Town far_ashby = town("village", {"Ashby"}, at(60, 40), "Eastshire");
        town("hamlet", {"Pen Hill"}, at(5, -20), "Westshire");
        town("hamlet", {"Mount"}, at(20, -30), "Westshire");
        const Town castle = district(port, "Castle", at(0.5, 0.5));

        street(
            port, {"Great Market Street", "Stryd Fawr"}, at(1, 0),
            {{.number = "2", .position = at(1, -0.1), .postcode = "WP1 1AA"},
             {.number = "10-14", .position = at(1, 0.1), .postcode = "WP1 1AA"},
             {.number = "12", .position = at(1, 0.2), .postcode = "WP1 1AB"},
             {.number = "16", .position = at(1, 0.3), .postcode = "WP1 1AB", .estimated = true},
             {.number = "18a", .position = at(1, 0.4), .postcode = "WP1 1AB"}});
        street(port, {"Great Market St."}, at(1.2, 0.1));
        street(port, {"Stryd Fawr / Great Market Street"}, at(0.8, 0.1));
        street(mill, {"Great Market Street"}, at(40, 10.5));
        street(
            castle, {"High Street", "A47"}, at(0.5, 0.7),
            {{.number = "3", .position = at(0.5, 0.8), .postcode = "WP1 2BB"}});
        street(mill, {"High Street"}, at(40, 10));
        street(near_ashby, {"Station Road"}, at(10, 10));
        street(port, {"St Mary Street"}, at(0.2, 0.2));
        street(port, {"Western Avenue"}, at(-3, 2));

        poi(port, "historic=castle", {"Westport Castle", "Castell Porth Gorllewin"}, at(0.4, 0.6));
        poi(far_ashby, "historic=castle", {"Ashby Castle"}, at(60, 41));
        poi(port, "railway=station", {"Westport Central"}, at(-0.5, -0.5));
        poi(mill, "railway=station", {"Millford"}, at(40.5, 10));
        poi(port, "amenity=parking", {"Quay Car Park"}, at(-0.6, -0.5));
        poi(port, "amenity=parking", {}, at(0.4, 0.7));
        poi(mill, "amenity=parking", {}, at(40.5, 10.1));
        poi(end, "natural=peak", {"Pen Hill"}, at(-20, 30));
        poi(end, "amenity=parking", {"Mountain Car Park"}, at(-20, 31));
        poi(port, "amenity=fuel", {}, at(2, 2), "Shell");
        poi(port, "amenity=fuel", {"Harbour Garage"}, at(0.3, 0));
        poi(mill, "amenity=fuel", {"Mill Fuels"}, at(40, 11));
        poi(port, "shop=supermarket", {"Tesco Extra"}, at(-3.2, 2.5), "Tesco");
        poi(port, "shop=supermarket", {"Tesco Superstore"}, at(3, 3), "Tesco");
        poi(mill, "shop=supermarket", {"Tesco"}, at(41, 10), "Tesco");
        poi(mill, "shop=convenience", {"Co-op Food"}, at(40.1, 10.2));
        poi(port, "amenity=pub", {"Ridge End"}, at(8, 0));
        poi(port, "amenity=university", {"University of Sampleland"}, at(1, 1));
        poi(port, "amenity=hospital", {"St Marys Hospital"}, at(4, 0));
        poi(port, "amenity=bar", {"3 High"}, at(0.1, 0.1));
        town("village", {"Tal-y-bont"}, at(-10, -10), "Westshire");
        index.entries[0].row.osm = 1;

        const auto postcode = [&](const QString &name, GeoCoord position) {
            index.postcodes[QString(name).remove(' ')] = {.name = name, .position = position, .town = "Westport"};
        };
        postcode("WP1 1AA", at(1, 0));
        postcode("WP1 1AB", at(1, 0.3));
        postcode("WP1 2BB", at(0.5, 0.8));
        postcode("WP10 1AA", at(9, 0));
    }
};

/** @brief Two packages with a border from the north to the south, and what is there in both of them
 *
 * Both have what is up to 100 m outside of their area, with their own numbers for it. */
struct Neighbours {
    Region west, east;
    RegionPackage west_package, east_package;
    Region::Town west_town, east_town;

    Neighbours() {
        const auto area = [](double from, double to) {
            const GeoCoord a = at(from, -50), b = at(to, 50);
            return std::vector<RegionPackage::Polygon>{
                {{{a.lat, a.lng}, {a.lat, b.lng}, {b.lat, b.lng}, {b.lat, a.lng}, {a.lat, a.lng}}}};
        };
        west_package.area = area(-50, 0);
        east_package.area = area(0, 50);
        west.index.entries.clear();
        east.index.entries.clear();
        west.index.postcodes.clear();
        east.index.postcodes.clear();
        west_town = west.town("town", {"Leftbridge"}, at(-10, 0), "Westshire");
        /* other ids than in the other map */
        for (int i = 0; i < 3; i++) east.town("hamlet", {QStringLiteral("Corner %1").arg(i)}, at(30, i), "Eastshire");
        east_town = east.town("town", {"Rightford"}, at(3, 0), "Eastshire");
    }
    /** The same object in both maps */
    void poi(int osm, const QString &tag, const QStringList &west_names, const QStringList &names, GeoCoord position) {
        west.poi(west_town, tag, west_names, position);
        west.index.entries.back().row.osm = osm;
        east.poi(east_town, tag, names, position);
        east.index.entries.back().row.osm = osm;
    }
    std::array<SearchedMap, 2> maps() const {
        SearchedMap ret[] = {
            {MapId{1}, &west.index, "West", {"West", "Sampleland"}},
            {MapId{2}, &east.index, "East", {"East", "Sampleland"}}};
        ret[0].package = &west_package;
        ret[1].package = &east_package;
        return {ret[0], ret[1]};
    }
};

QStringList messages;

}  // namespace

/** All places are invented, the texts are of the same kinds as in plans/m2.4-search/queries.tsv */
class TestPlaceSearch : public QObject {
    Q_OBJECT

    const SearchWords m_words = SearchWords::load({"en"}, {"GB"}, QStringLiteral(NAVIT_TEST_CONFIG_DIR "/../search"));
    Region m_region;
    int m_questions = 0; /**< Of the last search */

    static SearchedMap mapOf(const Region &region, quint32 id = 1, const QString &name = QStringLiteral("Sampleland")) {
        return {MapId{id}, &region.index, name, {name, QStringLiteral("Gwlad Sampl"), QStringLiteral("UK")}};
    }
    PlaceResults search(const TextRequest &request, const SearchStop &stop = {}) {
        m_questions = 0;
        m_region.index.asked = [this] { m_questions++; };
        const SearchedMap map = mapOf(m_region);
        return find_places(request, {&map, 1}, m_words, stop);
    }
    PlaceResults search(const QString &text) { return search({.text = text, .center = harbour}); }

   private slots:
    void initTestCase() {
        QCOMPARE(m_words.languages, QStringList{"en"});
        QVERIFY(!m_words.postcodes.empty());
    }

    /** The first results */
    void finds_data() {
        QTest::addColumn<QString>("text");
        QTest::addColumn<QStringList>("first");
        const auto row = [](const char *text, const QStringList &first) { QTest::newRow(text) << text << first; };

        row("westport", {"Westport | Westshire"});
        row("WESTPO", {"Westport | Westshire"});
        row("porth gorllewin", {"Porth Gorllewin | Westshire"});
        /* the closer one, or the one in the county */
        row("ashby", {"Ashby | Westshire", "Ashby | Eastshire"});
        row("ashby eastshire", {"Ashby | Eastshire"});

        row("great market street",
            {"Great Market Street | Westport, Westshire", "Great Market Street | Millford, Eastshire"});
        row("great market street millford", {"Great Market Street | Millford, Eastshire"});
        row("westport high st", {"High Street | Castle, Westport"});
        row("high str", {"High Street | Castle, Westport", "High Street | Millford, Eastshire"});
        row("a47", {"A47 | Castle, Westport"});

        row("3 high street westport", {"High Street 3 | Castle, Westport"});
        row("High Street 3, Westport", {"High Street 3 | Castle, Westport"});
        row("flat 2, 3 high street, westport", {"High Street 3 | Castle, Westport"});
        /* exactly this number is better than a house with several ones, wherever they are in the list */
        row("12 great market street", {"Great Market Street 12 | Westport, Westshire"});
        row("11 great market street", {"Great Market Street 10-14 | Westport, Westshire"});
        row("2-4 great market street", {"Great Market Street 2 | Westport, Westshire"});
        row("18A Great Market Street", {"Great Market Street 18a | Westport, Westshire"});

        row("wp1 1aa", {"WP1 1AA | Westport"});
        row("wp11aa", {"WP1 1AA | Westport"});
        row("3 wp1 2bb", {"High Street 3 | Castle, Westport", "WP1 2BB | Westport"});
        row("high street wp1 2bb", {"High Street | Castle, Westport"});

        row("tesco", {"Tesco Extra | Westport, Westshire", "Tesco Superstore | Westport, Westshire",
                      "Tesco | Millford, Eastshire"});
        row("tesco millford", {"Tesco | Millford, Eastshire"});
        row("tesco near millford", {"Tesco | Millford, Eastshire"});
        /* the station doesn't have the words, and neither has the shop */
        row("tesco near westport castle",
            {"Tesco Superstore | Westport, Westshire", "Tesco Extra | Westport, Westshire"});
        row("shell", {"Shell | Westport, Westshire"});

        /* what people write in one word or in several ones, and with or without the last letter */
        row("mill ford", {"Millford | Eastshire"});
        row("ridge end", {"Ridgend | Westshire", "Ridge End | Westport, Westshire"});
        row("coop", {"Co-op Food | Millford, Eastshire"});
        row("st marys street", {"St Mary Street | Westport, Westshire"});
        row("saint mary's hospital", {"St Marys Hospital | Westport, Westshire"});
        /* a name with a number, and not only the house in a street that has the word */
        row("3 high", {"High Street 3 | Castle, Westport", "3 High | Westport, Westshire"});

        /* the region and the country aren't in the index */
        row("westport, sampleland, uk", {"Westport | Westshire"});
        row("ashby gwlad sampl", {"Ashby | Westshire"});
        row("university of sampleland", {"University of Sampleland | Westport, Westshire"});
    }
    void finds() {
        QFETCH(QString, text);
        QFETCH(QStringList, first);
        const PlaceResults results = search(text);
        QCOMPARE(describe(results, static_cast<std::size_t>(first.size())), first);
        QCOMPARE(results.corrected_text, QString());
        QCOMPARE(results.searched, QStringList{"Sampleland"});
        QVERIFY(results.failed.isEmpty());
        QVERIFY(!results.category);
    }

    void categories_data() {
        QTest::addColumn<QString>("text");
        QTest::addColumn<QStringList>("ids");
        QTest::addColumn<QString>("place");
        QTest::addColumn<QString>("first");
        const auto row = [](const char *text, const char *id, const char *place, const char *first) {
            QTest::newRow(text) << text << QStringList{id} << place << first;
        };
        row("petrol station", "fuel", "", "Harbour Garage | Westport, Westshire");
        row("petrol staton", "fuel", "", "Harbour Garage | Westport, Westshire");
        row("petrol station near me", "fuel", "", "Harbour Garage | Westport, Westshire");
        /* the whole region isn't a place to search around */
        row("petrol station in sampleland", "fuel", "", "Harbour Garage | Westport, Westshire");
        row("petrol station in the uk", "fuel", "", "Harbour Garage | Westport, Westshire");
        row("petrol station near sampleland, uk", "fuel", "", "Harbour Garage | Westport, Westshire");
        row("petrol station millford", "fuel", "Millford", "Mill Fuels | Millford, Eastshire");
        row("petrol station near millford", "fuel", "Millford", "Mill Fuels | Millford, Eastshire");
        row("parking near wp1 2bb", "parking", "WP1 2BB", " | Westport, Westshire");
        /* not only around towns */
        row("parking near westport castle", "parking", "Westport Castle", " | Westport, Westshire");
        /* the closest station, and not a place with this name */
        row("parking near train station", "parking", "Westport Central", "Quay Car Park | Westport, Westshire");
        row("parking near the train station", "parking", "Westport Central", "Quay Car Park | Westport, Westshire");
        row("parking near millford train station", "parking", "Millford", " | Millford, Eastshire");
        /* a mountain is more likely than a hamlet with the same name */
        row("pen hill car park", "parking", "Pen Hill", "Mountain Car Park | Ridgend, Westshire");
    }
    void categories() {
        QFETCH(QString, text);
        QFETCH(QStringList, ids);
        QFETCH(QString, place);
        QFETCH(QString, first);
        const PlaceResults results = search(text);
        QVERIFY(results.category);
        QCOMPARE(results.category->ids, ids);
        QCOMPARE(results.category->place, place);
        QCOMPARE(describe(results).value(0), first);
        QCOMPARE(results.corrected_text, QString());
        QCOMPARE(results.places[0].kind, Kind::Poi);
    }

    /** "castle" is also the end of a name */
    void nameWithCategory() {
        PlaceResults results = search(QStringLiteral("westport castle"));
        QCOMPARE(describe(results, 1), QStringList{"Westport Castle | Westport, Westshire"});
        QVERIFY(!results.category);
        results = search(QStringLiteral("shell garage"));
        QCOMPARE(describe(results, 1), QStringList{"Shell | Westport, Westshire"});
        QVERIFY(!results.category);
        results = search(QStringLiteral("station road"));
        QCOMPARE(describe(results, 1), QStringList{"Station Road | Ashby, Westshire"});
        QVERIFY(!results.category);
    }

    void coordinates() {
        const PlaceResults results = search(QStringLiteral("51.6, -3.2"));
        QCOMPARE(results.places.size(), 1u);
        const FoundPlace &place = results.places[0];
        QCOMPARE(place.kind, Kind::Coordinates);
        QCOMPARE(place.position, (GeoCoord{51.6, -3.2}));
        QVERIFY(!place.ref);
        QVERIFY(std::abs(*place.distance - 11'120) < 5);
        QCOMPARE(m_questions, 0);
        /* a link that shows the map around something */
        const auto link = search(QStringLiteral("https://www.google.com/maps/search/millford/@51.6,-3.2,12z"));
        QCOMPARE(link.places.front().name, "Millford");
        QCOMPARE(link.places.back().kind, Kind::Coordinates);
        QVERIFY(!link.places.front().from_route);
    }

    /** The user has to know that the rest of the route is missing, also if Navit has to search for the destination */
    void routesInLinks() {
        const QString route = QStringLiteral("https://www.google.com/maps/dir/?api=1&origin=Ashby&destination=");
        const auto position = search(route + "51.6,-3.2");
        QCOMPARE(position.places.size(), 1u);
        QCOMPARE(position.places[0].kind, Kind::Coordinates);
        QVERIFY(position.places[0].from_route);
        const auto address = search(route + "Millford");
        QCOMPARE(address.places.front().name, "Millford");
        QVERIFY(address.places.front().from_route);
        const auto named = search(QStringLiteral("Meet me here: geo:51.6,-3.2?q=51.6,-3.2(Old%20Mill)"));
        QCOMPARE(named.places.size(), 1u);
        QCOMPARE(named.places[0].name, "Old Mill");
        QVERIFY(!named.places[0].from_route);
    }

    void postcodes() {
        FoundPlace place = search(QStringLiteral("WP1 1AA")).places.at(0);
        QCOMPARE(place.kind, Kind::Postcode);
        QCOMPARE(place.address.postal, "WP1 1AA");
        QCOMPARE(place.address.town, "Westport");
        QVERIFY(!place.approximate);
        QCOMPARE(m_questions, 1);
        /* only WP1, and not WP10 */
        place = search(QStringLiteral("wp1")).places.at(0);
        QCOMPARE(place.kind, Kind::Postcode);
        QVERIFY(place.approximate);
        QCOMPARE(place.address.postal, QString());
        QVERIFY(MemoryPlaceIndex::distance(place.position, at(1, 0.4)) < 500);
        /* the map has only its neighbours */
        place = search(QStringLiteral("wp1 1az")).places.at(0);
        QCOMPARE(place.name, "WP11A");
        QVERIFY(place.approximate);
        /* a house that this postcode doesn't have */
        const PlaceResults results = search(QStringLiteral("7 wp1 2bb"));
        QCOMPARE(describe(results), QStringList{"WP1 2BB | Westport"});
        QVERIFY(search(QStringLiteral("zz9 9zz")).places.empty());
    }

    void houses() {
        FoundPlace place = search(QStringLiteral("16 great market street")).places.at(0);
        QCOMPARE(place.kind, Kind::House);
        QVERIFY(place.approximate);
        QCOMPARE(place.address.house_number, "16");
        QCOMPARE(place.address.street, "Great Market Street");
        QCOMPARE(place.address.postal, "WP1 1AB");
        QCOMPARE(place.address.country, "United Kingdom");
        QCOMPARE(place.position, at(1, 0.3));
        QCOMPARE(m_region.index.entries[place.ref.row - 1].row.names.first(), "Great Market Street");
        QCOMPARE(place.town_row, 1);
        QVERIFY(place.has_numbers);
        /* a house is the answer, nothing else has to be asked */
        QCOMPARE(m_questions, 2);
    }

    /** Most houses aren't in any map */
    void missingNumber() {
        const PlaceResults results = search(QStringLiteral("99 great market st westport"));
        QCOMPARE(results.places.size(), 1u);
        const FoundPlace &place = results.places[0];
        QCOMPARE(place.kind, Kind::Street);
        QCOMPARE(place.missing_number, "99");
        QCOMPARE(place.address.house_number, QString());
        QVERIFY(place.has_numbers);
        QCOMPARE(results.corrected_text, QString());
    }

    /** A street has a row for each spelling, and more */
    void streetOnlyOnce() {
        for (const char *text : {"great market st westport", "great market street westport", "stryd fawr westport"}) {
            const PlaceResults results = search(QString::fromLatin1(text));
            QCOMPARE(results.places.size(), 1u);
            /* the long piece, with all of the numbers */
            QCOMPARE(results.places[0].position, at(1, 0));
            QVERIFY(results.places[0].has_numbers);
        }
        const FoundPlace place = search(QStringLiteral("stryd fawr westport")).places.at(0);
        QCOMPARE(place.name, "Stryd Fawr");
        QCOMPARE(place.other_name, "Great Market Street");

        /* other streets with the same name stay */
        Region region;
        const Region::Town port{1, {"Westport"}, "Westshire"}, village{4, {"Ashby"}, "Westshire"};
        region.street(port, {"Church Road"}, at(0, 0));
        region.street(port, {"Church Rd"}, at(0.9, 0));
        region.street(port, {"Church Road"}, at(5, 0));
        region.street(village, {"Church Road"}, at(5.1, 0));
        region.street(village, {"Church Road"}, at(5.5, 0));
        const SearchedMap map = mapOf(region);
        const PlaceResults results = find_places({.text = "church road", .center = harbour}, {&map, 1}, m_words, {});
        QCOMPARE(
            describe(results), (QStringList{
                                   "Church Road | Westport, Westshire", "Church Road | Westport, Westshire",
                                   "Church Road | Ashby, Westshire"}));
    }

    void pointsOfInterest() {
        Region region;
        const Region::Town port{1, {"Westport"}, "Westshire"};
        region.poi(port, "amenity=toilets", {}, at(0.1, 0));
        region.index.entries.back().row.street = "Great Market Street";
        region.poi(port, "amenity=toilets", {}, at(0.1, 0.02));
        region.index.entries.back().row.operated_by = "Westport Council";
        region.index.entries.back().row.street = "Great Market Street";
        region.index.entries.back().row.house_number = "2";
        /* its building and its entrance */
        region.poi(port, "amenity=library", {"Harbour Library"}, at(3, 0));
        region.poi(port, "amenity=library", {"Harbour Library"}, at(3.02, 0));
        const SearchedMap map = mapOf(region);
        const auto find = [&](const char *text) {
            return find_places({.text = text, .center = harbour}, {&map, 1}, m_words, {});
        };
        const PlaceResults toilets = find("toilets");
        QCOMPARE(toilets.places.size(), 2u);
        QCOMPARE(toilets.places[0].name, QString());
        QCOMPARE(toilets.places[0].tag, "amenity=toilets");
        /* without a number the street is only the closest one */
        QVERIFY(toilets.places[0].address.near_street);
        QCOMPARE(toilets.places[1].name, "Westport Council");
        QVERIFY(!toilets.places[1].address.near_street);
        QCOMPARE(toilets.places[1].address.toString(), "Great Market Street 2, Westport, United Kingdom");
        QCOMPARE(find("harbour library").places.size(), 1u);
    }

    void distances() {
        TextRequest request{.text = "millford", .center = harbour};
        const auto distance = [&] { return *search(request).places.at(0).distance; };
        QVERIFY(std::abs(distance() - 41'200) < 100);
        /* the user looks at another part of the map */
        request.center = at(40, 0);
        request.vehicle = harbour;
        QVERIFY(std::abs(distance() - 41'200) < 100);
        request.vehicle.reset();
        QVERIFY(std::abs(distance() - 10'000) < 100);
        /* the results around the center are better, not the ones around the vehicle */
        request = {.text = "tesco", .center = at(40, 10), .vehicle = harbour};
        QCOMPARE(describe(search(request), 1), QStringList{"Tesco | Millford, Eastshire"});
    }

    void savedPlaces() {
        const QList<SavedPlace> saved = {
            {"Mum", at(1, 1)}, {"Millford office", at(40, 10)}, {"Millford gym", at(41, 10)}, {"Millford", at(42, 10)}};
        PlaceResults results = search({.text = "mum", .center = harbour, .saved = saved});
        QCOMPARE(results.places.size(), 1u);
        QCOMPARE(results.places[0].kind, Kind::Saved);
        QCOMPARE(results.places[0].saved, 0);
        QCOMPARE(results.places[0].position, at(1, 1));
        QVERIFY(!results.places[0].ref);
        results = search({.text = "millford", .center = harbour, .saved = saved});
        QCOMPARE(results.places[0].kind, Kind::Town);
        QCOMPARE(std::ranges::count(results.places, Kind::Saved, &FoundPlace::kind), 2);

        /* a typing error, but not if only exactly this text is searched */
        const auto countSaved = [&](const char *text, bool exact) {
            const auto found = search({.text = text, .center = harbour, .exact = exact, .saved = saved});
            return std::ranges::count(found.places, Kind::Saved, &FoundPlace::kind);
        };
        QCOMPARE(countSaved("milford office", false), 1);
        QCOMPARE(countSaved("milford office", true), 0);
        QCOMPARE(countSaved("millford off", true), 1);
    }

    /** An empty list is the worst answer, but the user has to see that it is for another text */
    void leavesWordsOut_data() {
        QTest::addColumn<QString>("text");
        QTest::addColumn<QString>("corrected");
        QTest::addColumn<QString>("first");
        const auto row = [](const char *text, const char *corrected, const char *first) {
            QTest::newRow(text) << text << corrected << first;
        };
        row("Great xyzzy Market Street, Millford", "Great Market Street, Millford",
            "Great Market Street | Millford, Eastshire");
        row("3 High Street Xyzzy", "3 High Street", "High Street 3 | Castle, Westport");
        row("Xyzzy Westport", "Westport", "Westport | Westshire");
        row("foo bar Millford", "Millford", "Millford | Eastshire");
        row("parking near mount Westport-Castle", "parking near Westport-Castle", " | Westport, Westshire");
        row("parking near Xyzzy", "parking", "Quay Car Park | Westport, Westshire");
        /* the town of an address isn't in the map */
        row("3 High Street, Xyzzy", "3 High Street", "High Street 3 | Castle, Westport");
        row("High Street, Xyzzy, Plugh", "High Street", "High Street | Castle, Westport");
        /* the name of a house, or a shop that isn't there */
        row("Rose Cottage, 3 High Street, Westport", "3 High Street, Westport", "High Street 3 | Castle, Westport");
        row("Tesco, Unit 5, 3 High Street, Westport", "Unit 5, 3 High Street, Westport",
            "High Street 3 | Castle, Westport");
        /* a shop doesn't know its street, but it is close to it */
        row("tesco extra western avenue", "tesco extra", "Tesco Extra | Westport, Westshire");
        row("western avenue tesco", "tesco", "Tesco Extra | Westport, Westshire");
    }
    void leavesWordsOut() {
        QFETCH(QString, text);
        QFETCH(QString, corrected);
        QFETCH(QString, first);
        PlaceResults results = search(text);
        QCOMPARE(describe(results).value(0), first);
        QCOMPARE(results.corrected_text, corrected);
        QVERIFY(results.leaves_words_out);
        QVERIFY2(m_questions <= 40, qPrintable(QString::number(m_questions)));
        /* "only this text" */
        results = search({.text = text, .center = harbour, .exact = true});
        QVERIFY(results.places.empty());
        QCOMPARE(results.corrected_text, QString());
    }

    /** The text that was really searched is in the spelling of the user, and only the wrong words are different */
    void correctsErrors_data() {
        QTest::addColumn<QString>("text");
        QTest::addColumn<QString>("corrected");
        QTest::addColumn<QString>("first");
        const auto row = [](const char *text, const char *corrected, const char *first) {
            QTest::newRow(text) << text << corrected << first;
        };
        row("wesport cstle", "westport castle", "Westport Castle | Westport, Westshire");
        /* only the first word is wrong, the other one is nearly the "Castell" of the map */
        row("wesport castel", "westport castel", "Westport Castle | Westport, Westshire");
        row("Great Markte Street, Millford", "Great Market Street, Millford",
            "Great Market Street | Millford, Eastshire");
        row("wsetern avenue", "western avenue", "Western Avenue | Westport, Westshire");
        row("Univeristy of Smapleland", "University of Sampleland", "University of Sampleland | Westport, Westshire");
        /* the number stays */
        row("3 hihg street westport", "3 high street westport", "High Street 3 | Castle, Westport");
        row("12 great markte street", "12 great market street", "Great Market Street 12 | Westport, Westshire");
        row("hihg street wp1 2bb", "high street wp1 2bb", "High Street | Castle, Westport");
        row("petrol station millfrod", "petrol station millford", "Mill Fuels | Millford, Eastshire");
        row("tesco near millfrod", "tesco near millford", "Tesco | Millford, Eastshire");
        /* together or apart, and with an error as well */
        row("westportcstle", "westport castle", "Westport Castle | Westport, Westshire");
        row("mill frod", "millford", "Millford | Eastshire");
        /* the accents and capital letters of the map */
        row("Caffi Tŷ Gwyyn", "Caffi Tŷ Gwŷn", "Caffi Tŷ Gwŷn | Millford, Eastshire");
    }
    void correctsErrors() {
        QFETCH(QString, text);
        QFETCH(QString, corrected);
        QFETCH(QString, first);
        Region region;
        region.poi({2, {"Millford"}, "Eastshire"}, "amenity=cafe", {"Caffi Tŷ Gwŷn"}, at(40, 10));
        int questions = 0;
        region.index.asked = [&] { questions++; };
        const SearchedMap map = mapOf(region);
        const auto find = [&](bool exact) {
            return find_places({.text = text, .center = harbour, .exact = exact}, {&map, 1}, m_words, {});
        };
        const PlaceResults results = find(false);
        QCOMPARE(describe(results).value(0), first);
        QCOMPARE(results.corrected_text, corrected);
        QVERIFY(!results.leaves_words_out);
        QVERIFY(results.is_complete);
        QVERIFY2(questions <= 25, qPrintable(QString::number(questions)));
        /* "only this text" */
        const PlaceResults exact = find(true);
        QVERIFY(describe(exact).value(0) != first);
        QCOMPARE(exact.corrected_text, QString());
        /* the corrected text is what somebody could have typed */
        text = corrected;
        const PlaceResults same = find(false);
        QCOMPARE(same.corrected_text, QString());
        QCOMPARE(describe(same).value(0), first);
    }

    /** Nobody can tell a rare name from an error in the map, so what was typed always stays at the top. Only a town
     * with a similar name can be before it. */
    void rareWords() {
        Region region;
        const Region::Town port{1, {"Westport"}, "Westshire"};
        region.town("village", {"Murton"}, at(12, 0), "Westshire");
        for (int i = 0; i < 40; i++) {
            region.poi(port, "leisure=playground", {QStringLiteral("Playground %1").arg(i)}, at(i, 1));
            region.poi(port, "natural=beach", {QStringLiteral("Beach %1").arg(i)}, at(i, 2));
            region.street(port, {QStringLiteral("Murton Lane %1").arg(i)}, at(i, 3));
        }
        region.poi(port, "amenity=childcare", {"Little Playgroup"}, at(50, 1));
        region.poi(port, "historic=ruins", {"Dam Breach"}, at(50, 2));
        region.street(port, {"Mutton Dingle"}, at(50, 3));
        region.street({3, {"Ridgend"}, "Westshire"}, {"Wesport Close"}, at(50, 4));
        const SearchedMap map = mapOf(region);
        const auto find = [&](const char *text) {
            return find_places({.text = text, .center = harbour}, {&map, 1}, m_words, {});
        };
        for (const char *text : {"playgroup", "playgroup ", "Playgroup westport"}) {
            QCOMPARE(describe(find(text)), QStringList{"Little Playgroup | Westport, Westshire"});
            QCOMPARE(find(text).corrected_text, QString());
        }
        QCOMPARE(describe(find("breach ")), QStringList{"Dam Breach | Westport, Westshire"});
        /* a village is only a proposal */
        PlaceResults results = find("mutton ");
        QCOMPARE(describe(results), (QStringList{"Mutton Dingle | Westport, Westshire", "Murton | Westshire"}));
        QCOMPARE(results.corrected_text, QString());
        /* an error in the map */
        results = find("Wesport");
        QCOMPARE(describe(results, 2), (QStringList{"Westport | Westshire", "Wesport Close | Ridgend, Westshire"}));
        QCOMPARE(results.corrected_text, "Westport");
        QVERIFY(results.places.size() > 2);
        QVERIFY(find("wesport close").corrected_text.isEmpty());
    }

    /** The town must be found although a favourite there has a similar name */
    void savedPlacesAndErrors() {
        QList<SavedPlace> saved = {{.label = "Mum Westport", .geo = at(1, 1)}};
        const auto find = [&](const char *text, bool exact = false) {
            return search({.text = text, .center = harbour, .exact = exact, .saved = saved});
        };
        PlaceResults results = find("wesptort");
        QCOMPARE(describe(results).value(0), "Westport | Westshire");
        QCOMPARE(results.corrected_text, "westport");
        QVERIFY(describe(results).contains("Mum Westport"));
        QVERIFY(find("wesptort", true).places.empty());
        /* no words are left out if a favourite fits */
        QCOMPARE(describe(find("mum wesptort")), QStringList{"Mum Westport"});
        /* it has the text exactly as it was typed */
        saved[0].label = "Wesptort";
        results = find("wesptort");
        QCOMPARE(describe(results), QStringList{"Wesptort"});
        QCOMPARE(results.corrected_text, QString());
    }

    /** They are searched again with the corrected text */
    void postcodeAndErrors() {
        for (const char *text : {"wp1 1aa millfrod", "3 wp1 1aa millfrod", "wp1 millfrod"}) {
            const QStringList found = describe(search(QString::fromLatin1(text)));
            QVERIFY2(!found.isEmpty(), text);
            QVERIFY2(QSet<QString>(found.begin(), found.end()).size() == found.size(), qPrintable(found.join(u';')));
        }
    }

    /** A word that isn't in the map must not become two others. "belfast" would be "bell" and "fast", and then one of
     * them would be left out. */
    void neverTakesUnknownWordsApart() {
        Region region;
        const Region::Town port{1, {"Westport"}, "Westshire"};
        for (int i = 0; i < 12; i++) {
            const auto add = [&](const char *name) {
                region.street(port, {QStringLiteral("%1 %2").arg(QLatin1StringView(name)).arg(i + 30)}, at(i, i));
            };
            for (const char *name :
                 {"Four Bells Lane", "Fast Lane", "Stone Lane", "Hedge Road", "Health Centre", "Row Lane", "Units 12",
                  "Port Lane", "South Road", "Stone Hen Lane"})
                add(name);
        }
        region.street({2, {"South Hill"}, "Eastshire"}, {"Port Square"}, at(45, 0));
        region.poi(port, "aeroway=aerodrome", {"Harbour Airport"}, at(5, 5));
        const SearchedMap map = mapOf(region);
        const auto find = [&](const QString &text) {
            return find_places({.text = text, .center = harbour}, {&map, 1}, m_words, {});
        };
        for (const char *text :
             {"belfast", "belfast ", "stonehedge", "stonehenge", "portsmouth", "unit12", "heathrow"}) {
            const PlaceResults results = find(text);
            QVERIFY2(
                results.places.empty() && results.is_complete,
                qPrintable(QLatin1StringView(text) + QStringLiteral(": ") + results.corrected_text));
        }
        /* what the user has typed is left out as a whole */
        PlaceResults results = find("heathrow airport");
        QCOMPARE(describe(results), QStringList{"Harbour Airport | Westport, Westshire"});
        QCOMPARE(results.corrected_text, "airport");
        QVERIFY(results.leaves_words_out);
        results = find("unit12 high street");
        QCOMPARE(results.corrected_text, "high street");
        QCOMPARE(describe(results).value(0), "High Street | Castle, Westport");
        /* these really are two words, in a name or as a name and its town */
        QCOMPARE(find("healthcnetre").corrected_text, "health centre");
        QCOMPARE(find("harbourairport").corrected_text, QString());
    }

    /** "tescocardiff": both parts are known, and long enough. It is the same with each letter. */
    void nameAndTownInOneWord() {
        Region region;
        for (int i = 0; i < 6; i++)
            region.poi({2, {"Millford"}, "Eastshire"}, "shop=bakery", {"Greggs"}, at(40 + i, 9));
        const SearchedMap map = mapOf(region);
        for (const char *text : {"greggsmillford ", "greggsmillford", "greggsmillfo"}) {
            const PlaceResults results = find_places({.text = text, .center = harbour}, {&map, 1}, m_words, {});
            QCOMPARE(describe(results).value(0), "Greggs | Millford, Eastshire");
            QVERIFY(results.corrected_text.startsWith("greggs millfo"));
        }
    }

    /** The place of a category isn't in the list, so nobody would see that it is another one */
    void categoryNearAnotherPlace() {
        Region region;
        region.town("village", {"Bedlinog"}, at(40, 0), "Eastshire");
        region.street({2, {"Millford"}, "Eastshire"}, {"Billingham Crescent"}, at(40, 10));
        const SearchedMap map = mapOf(region);
        const auto find = [&](const char *text) {
            return find_places({.text = text, .center = harbour}, {&map, 1}, m_words, {});
        };
        for (const char *text :
             {"petrol station berlin", "petrol station in berlin", "petrol station birmingham",
              "petrol stations near birmingham"}) {
            const PlaceResults results = find(text);
            QCOMPARE(describe(results).value(0), "Harbour Garage | Westport, Westshire");
            QVERIFY(results.leaves_words_out);
            QVERIFY(results.category && results.category->place.isEmpty());
        }
        /* the whole name with two errors */
        const PlaceResults results = find("petrol station in bedlynok");
        QCOMPARE(results.corrected_text, "petrol station in bedlinog");
        QCOMPARE(describe(results).value(0), "Mill Fuels | Millford, Eastshire");
        QVERIFY(!results.leaves_words_out);
    }

    /** With an error in what is left */
    void correctsAndLeavesOut() {
        const PlaceResults results = search(QStringLiteral("Xyzzyplugh Millfrod"));
        QCOMPARE(describe(results).value(0), "Millford | Eastshire");
        QCOMPARE(results.corrected_text, "Millford");
        QVERIFY(results.leaves_words_out);
    }

    /** Nearly all short words are similar to another one, and another number is another place */
    void neverCorrects() {
        for (const char *text :
             {"3 hgh", "a48", "wp1 9zz", "wp2 1aa", "cf10 1ab", "14 wp1 2bb", "51.5, -3.2", "teb", "1234567", "2222",
              "w1p 1aa"}) {
            const PlaceResults results = search(QString::fromLatin1(text));
            QVERIFY2(
                results.corrected_text.isEmpty() || results.leaves_words_out,
                qPrintable(text + QStringLiteral(": ") + results.corrected_text));
            for (const QString &word : normalised_words(results.corrected_text))
                QVERIFY2(normalised_words(QString::fromLatin1(text)).contains(word), text);
        }
    }

    /** What was typed until now is right, so it would only be annoying */
    void neverCorrectsABeginning() {
        for (const char *name :
             {"westport castle", "great market street millford", "university of sampleland", "ashby castle",
              "3 high street westport", "petrol station near millford", "parking near westport castle",
              "tesco superstore", "harbour garage", "st marys hospital", "station road ashby"}) {
            for (QString text = name; !text.isEmpty(); text.chop(1)) {
                const PlaceResults results = search(text);
                QVERIFY2(
                    results.corrected_text.isEmpty() || results.leaves_words_out,
                    qPrintable(text + QStringLiteral(": ") + results.corrected_text));
                QVERIFY2(!results.places.empty() || text.size() < 5, qPrintable(text));
            }
        }
    }

    /** The error is in the beginning of a word that isn't finished yet */
    void correctsAnUnfinishedWord() {
        const PlaceResults results = search(QStringLiteral("univeristy of smaplel"));
        QCOMPARE(describe(results).value(0), "University of Sampleland | Westport, Westshire");
        QCOMPARE(results.corrected_text, "university of sampleland");
        /* too short: that can still become anything */
        QVERIFY(search(QStringLiteral("wset")).places.empty());
        /* with a space behind it the word is finished */
        QVERIFY(search(QStringLiteral("smaplel ")).places.empty());
    }

    /** The map has the words, only not together. Where nobody can say whether they are, nothing is corrected. */
    void correctsKnownWords() {
        Region region, broken;
        broken.index.is_broken = true;
        const Region::Town port{1, {"Westport"}, "Westshire"};
        for (int i = 0; i < 6; i++) region.street(port, {QStringLiteral("Conway Road %1").arg(i)}, at(i, 0));
        region.poi(port, "leisure=marina", {"Conwy Marina"}, at(30, 30));
        const SearchedMap maps[] = {mapOf(region), mapOf(broken, 2, "Brokenland")};
        const auto find = [&](std::size_t count, const char *text) {
            return find_places({.text = text, .center = harbour}, std::span(maps).first(count), m_words, {});
        };
        PlaceResults results = find(1, "conway marina");
        QCOMPARE(describe(results), QStringList{"Conwy Marina | Westport, Westshire"});
        QCOMPARE(results.corrected_text, "conwy marina");
        results = find(2, "conway marina");
        QVERIFY(results.corrected_text.isEmpty() || results.leaves_words_out);
        QCOMPARE(results.failed, QStringList{"Brokenland"});
        /* the word isn't anywhere, that is different */
        results = find(2, "conwey marina");
        QCOMPARE(results.corrected_text, "conwy marina");
    }

    /** Only if none of them has something with all words, and it doesn't matter which one is the first */
    void correctsForAllMaps() {
        Region other;
        other.index.entries.clear();
        const auto town = other.town("town", {"Milford"}, at(80, 0), "Farshire");
        other.poi(town, "tourism=museum", {"Museum of Liverpool"}, at(80, 1));
        SearchedMap maps[] = {mapOf(m_region), mapOf(other, 2, "Farland")};
        m_region.index.asked = [] {};
        const auto find = [&](std::size_t count, const char *text) {
            return find_places({.text = text, .center = harbour}, std::span(maps).first(count), m_words, {});
        };
        const PlaceResults one = find(1, "Milford Farshrie");
        QCOMPARE(one.corrected_text, "Millford");
        for (int i = 0; i < 2; i++) {
            /* both names fit without a correction: a double letter isn't an error */
            QCOMPARE(find(2, "milford").corrected_text, QString());
            /* what one map needs is an error, but the other one has it */
            PlaceResults results = find(2, "museum of liverpool");
            QCOMPARE(results.corrected_text, QString());
            QCOMPARE(describe(results), QStringList{"Museum of Liverpool | Milford, Farshire"});
            /* each error can be in another map */
            results = find(2, "museum livrepool");
            QCOMPARE(results.corrected_text, "museum liverpool");
            QCOMPARE(find(2, "wesport cstle").corrected_text, "westport castle");
            std::swap(maps[0], maps[1]);
        }
    }

    /** They are only needed for errors */
    void wordsOfTheMap() {
        int asked = 0;
        std::shared_ptr<const Vocabulary> list;
        SearchedMap map = mapOf(m_region);
        map.vocabulary = [&](const SearchStop &) {
            asked++;
            return list;
        };
        m_region.index.asked = [] {};
        const auto find = [&](const char *text, const SearchStop &stop = {}) {
            return find_places({.text = text, .center = harbour}, {&map, 1}, m_words, stop);
        };
        for (const char *text :
             {"westport", "great market street millford", "3 high street", "wp1 1aa", "wp9 9zz", "petrol station",
              "51.5, -3.2", "zzz", ""})
            QVERIFY(find(text).is_complete);
        QCOMPARE(asked, 0);
        /* nobody could look for errors, so "nothing found" would be wrong */
        PlaceResults results = find("wesport cstle");
        QCOMPARE(asked, 1);
        QVERIFY(results.places.empty());
        QVERIFY(!results.is_complete);
        QCOMPARE(results.searched, QStringList{"Sampleland"});

        /* the file is made so that the words of the index are other ones, or none */
        const auto read = [&](const QStringList &words) {
            struct Index : MemoryPlaceIndex {
                QStringList words;
                bool vocabulary(const std::function<void(QStringView, int)> &found, const SearchStop &) const override {
                    for (const QString &word : words) found(word, 5);
                    return true;
                }
            } index;
            index.words = words;
            return Vocabulary::read(index, {});
        };
        for (const QStringList &words :
             {QStringList(),
              {"castele", "westpor"},
              {"west port", " ", "castel*", "\"", "castle OR"},
              {QString(QChar(0xD800)), "castel\n", "CASTLE", "Castel"}}) {
            list = read(words);
            results = find("wesport cstle");
            QVERIFY(results.places.empty());
            QVERIFY(results.is_complete);
        }

        /* the user types on while it waits */
        std::atomic<bool> canceled = false;
        map.vocabulary = [&](const SearchStop &stop) {
            canceled = true;
            return stop.isDue() ? nullptr : Vocabulary::read(m_region.index, {});
        };
        QCOMPARE(find("wesport cstle", SearchStop(&canceled)), PlaceResults());
        /* the time to wait isn't the time of the search */
        map.vocabulary = [&](const SearchStop &) {
            QTest::qSleep(700);
            return Vocabulary::read(m_region.index, {});
        };
        results = find("wesport cstle", SearchStop().within(600ms));
        QCOMPARE(results.corrected_text, "westport castle");
        QVERIFY(results.is_complete);
    }

    /** All of its words are similar to each other */
    void hugeListOfWords() {
        struct Index : MemoryPlaceIndex {
            bool vocabulary(const std::function<void(QStringView, int)> &found, const SearchStop &) const override {
                for (int i = 0; i < 400'000; i++) {
                    QString word("westportxx");
                    for (int k = 0, rest = i; k < 6; k++, rest /= 10) word[k * 3 % 10] = QChar(u'a' + rest % 10);
                    found(word, 5);
                }
                return true;
            }
        } index;
        const auto list = Vocabulary::read(index, {});
        SearchedMap map = mapOf(m_region);
        map.vocabulary = [&](const SearchStop &) { return list; };
        m_region.index.asked = [] {};
        QString text;
        for (int i = 0; i < 30; i++) text += QStringLiteral("westp%1rtxx ").arg(QChar(u'a' + i % 26));
        QElapsedTimer timer;
        timer.start();
        find_places({.text = text, .center = harbour}, {&map, 1}, m_words, SearchStop().within(500ms));
        QVERIFY2(timer.elapsed() < 5'000, qPrintable(QString::number(timer.elapsed())));
    }

    /** A chain has more shops than the index returns, and the ones around the vehicle aren't the right ones */
    void shopWithAddress() {
        Region region;
        const Region::Town port{1, {"Westport"}, "Westshire"}, far{9, {"Farport"}, "Farshire"};
        for (int i = 0; i < 150; i++) region.poi(port, "shop=bakery", {"Greggs"}, at(i * 0.05, 1));
        region.street(
            far, {"Long Lane"}, at(100, 0),
            {{.number = "3", .position = at(100, 0.1)}, {.number = "90", .position = at(100, 0.9)}});
        region.poi(far, "shop=bakery", {"Greggs"}, at(100, 0.95));
        region.index.entries.back().row.street = "Long Lane";
        region.poi(far, "shop=bakery", {"Greggs"}, at(100.2, 0.1));
        region.index.entries.back().row.street = "Other Lane";
        const SearchedMap map = mapOf(region);
        const auto find = [&](const char *text) {
            return find_places({.text = text, .center = harbour}, {&map, 1}, m_words, {});
        };
        for (const char *text :
             {"Greggs, 90 Long Lane, Farport", "Greggs, Long Lane, Farport", "Greggs, 5 Long Lane, Farport, UK",
              "greggs long lane", "greggs long lane farport"}) {
            const PlaceResults results = find(text);
            QCOMPARE(describe(results), QStringList{"Greggs | Farport, Farshire"});
            QCOMPARE(results.places[0].position, at(100, 0.95));
            /* it has all words of the text */
            QCOMPARE(results.corrected_text, QString());
        }
        /* there is none in this house */
        const PlaceResults results = find("Greggs, 3 Long Lane, Farport");
        QCOMPARE(describe(results, 1), QStringList{"Long Lane 3 | Farport, Farshire"});
        QCOMPARE(results.corrected_text, "3 Long Lane, Farport");
        /* the postcode alone isn't enough */
        const PlaceResults house = search(QStringLiteral("Rose Cottage, 3 High Street, Westport WP1 2BB"));
        QCOMPARE(describe(house), (QStringList{"High Street 3 | Castle, Westport", "WP1 2BB | Westport"}));
        QCOMPARE(house.corrected_text, "3 High Street, Westport WP1 2BB");
    }

    /** The postcode says which one of the streets is meant, also if only another one has the number */
    void addressWithPostcode() {
        Region region;
        const Region::Town port{1, {"Westport"}, "Westshire"}, mill{2, {"Millford"}, "Eastshire"};
        region.street(port, {"Mill Lane"}, at(1, 0), {{.number = "2", .position = at(1, 0), .postcode = "WP1 1AA"}});
        region.street(
            mill, {"Mill Lane"}, at(9.5, 0), {{.number = "7", .position = at(9.5, 0), .postcode = "WP10 1AA"}});
        const SearchedMap map = mapOf(region);
        const auto find = [&](const char *text) {
            return find_places({.text = text, .center = at(9.5, 0)}, {&map, 1}, m_words, {});
        };
        for (const char *text : {"7 Mill Lane, WP1 1AA", "7 mill lane wp1"}) {
            const PlaceResults results = find(text);
            QCOMPARE(describe(results, 1), QStringList{"Mill Lane | Westport, Westshire"});
            QCOMPARE(results.places[0].missing_number, "7");
            QVERIFY(!describe(results).contains("Mill Lane 7 | Millford, Eastshire"));
        }
        QCOMPARE(describe(find("7 mill lane wp10 1aa"), 1), QStringList{"Mill Lane 7 | Millford, Eastshire"});
        /* no street with this name is close to it */
        QCOMPARE(describe(find("12 great market st wp10 1aa")), QStringList{"WP10 1AA | Westport"});
    }

    /** How maps write the numbers of houses */
    void numbersOfHouses_data() {
        QTest::addColumn<QString>("text");
        QTest::addColumn<QString>("number");
        const auto row = [](const char *text, const char *number) {
            QTest::newRow(text) << QString::fromUtf8(text) << QString::fromUtf8(number);
        };
        /* two numbers of the same house, and not a range */
        row("300 long lane", "");
        row("1432 long lane", "12/1432");
        row("35 long lane", "730/35");
        row("41 long lane", "40-42;50");
        row("50 long lane", "40-42;50");
        row("62 long lane", "۶۲");
        row("۶۲ long lane", "۶۲");
    }
    void numbersOfHouses() {
        QFETCH(QString, text);
        QFETCH(QString, number);
        Region region;
        std::vector<PlaceIndex::House> houses;
        for (const char *one : {"12/1432", "730/35", "40-42;50", "۶۲"})
            houses.push_back({.number = QString::fromUtf8(one), .position = harbour});
        region.street({1, {"Westport"}, "Westshire"}, {"Long Lane"}, harbour, houses);
        const SearchedMap map = mapOf(region);
        const PlaceResults results = find_places({.text = text, .center = harbour}, {&map, 1}, m_words, {});
        QCOMPARE(results.places.at(0).address.house_number, number);
        QCOMPARE(results.places.at(0).missing_number.isEmpty(), !number.isEmpty());
    }

    /** That a number is missing is only said if the numbers were read */
    void unknownNumbers() {
        Region region;
        for (int i = 0; i < 50; i++) {
            region.street(
                {i + 100, {QStringLiteral("Town %1").arg(i)}, "Westshire"}, {"Long Lane"}, at(i * 2, 0),
                {{.number = "12", .position = at(i * 2, 0)}});
        }
        const SearchedMap map = mapOf(region);
        const auto find = [&](const char *text) {
            return find_places({.text = text, .center = harbour}, {&map, 1}, m_words, {});
        };
        const auto missing = [](const PlaceResults &results) {
            return std::ranges::count_if(
                results.places, [](const FoundPlace &place) { return !place.missing_number.isEmpty(); });
        };
        PlaceResults results = find("12 long lane");
        QCOMPARE(results.places.size(), 50u);
        QCOMPARE(missing(results), 0);
        QCOMPARE(missing(find("99 long lane")), 40);
        /* the file can't be read any more after the streets */
        int questions = 0;
        region.index.asked = [&] { region.index.is_broken = ++questions >= 2; };
        results = find("12 long lane");
        QCOMPARE(results.places.size(), 50u);
        QCOMPARE(missing(results), 0);
        QCOMPARE(results.failed, QStringList{"Sampleland"});
    }

    /** Most car parks have none, but this isn't "near me" */
    void categoryAroundPlaceWithoutName() {
        Region region;
        const Region::Town port{1, {"Westport"}, "Westshire"};
        region.poi(port, "amenity=parking", {}, at(0.5, 0));
        region.poi(port, "amenity=atm", {"Bank"}, at(0.6, 0));
        const SearchedMap map = mapOf(region);
        const PlaceResults results =
            find_places({.text = "atm near the car park", .center = harbour}, {&map, 1}, m_words, {});
        QCOMPARE(results.category->place, "car park");
        QCOMPARE(results.category->center, at(0.5, 0));
    }

    /** The same order as in the list with all of them. Somebody who has typed a name wants to see that place. */
    void openPlacesFirst() {
        Region region;
        const Region::Town port{1, {"Westport"}, "Westshire"};
        for (const char *tag : {"amenity=fuel", "amenity=restaurant"}) {
            for (const char *hours : {"540-541", "", "0-10080"}) {
                const QString name = QString(
                                         *hours == '5' ? "Bright %1"
                                         : *hours      ? "Bright %1 Always"
                                                       : "Bright %1 Unknown")
                                         .arg(tag[8]);
                region.poi(port, tag, {name}, at(0.1 * double(region.index.entries.size() + 1), 0));
                if (*hours) region.index.entries.back().details = {{.poi = 0, .key = "hours", .value = hours}};
            }
        }
        RegionPackage package;
        package.timezone = "Europe/London";
        package.build = 2026010101;
        SearchedMap map = mapOf(region);
        const auto find = [&](const char *text) {
            const PlaceResults results = find_places({.text = text, .center = harbour}, {&map, 1}, m_words, {});
            QStringList ret;
            for (const FoundPlace &place : results.places) {
                /* the region has others as well */
                if (place.name.startsWith("Bright")) ret << place.name;
            }
            return ret;
        };
        Clock::set(QDateTime::fromString("2026-11-18T12:00:00Z", Qt::ISODate));
        const QStringList as_before{"Bright f", "Bright f Unknown", "Bright f Always"};
        const QStringList open_first{"Bright f Unknown", "Bright f Always", "Bright f"};
        QCOMPARE(find("petrol station"), as_before); /* nobody knows the zone */
        map.package = &package;
        QCOMPARE(find("petrol station"), open_first);
        QCOMPARE(find("bright f").value(0), "Bright f");
        QCOMPARE(find("restaurant"), (QStringList{"Bright r", "Bright r Unknown", "Bright r Always"}));
        const PlaceResults results = find_places({.text = "bright f", .center = harbour}, {&map, 1}, m_words, {});
        QVERIFY(results.places[0].hours.hours.isKnown());
        Clock::set({});
    }

    /** "restaurant open now": the words are a filter */
    void onlyOpenPlaces() {
        const auto finished = qScopeGuard([] { Clock::set({}); });
        Clock::set(QDateTime::fromString("2026-11-18T12:00:00Z", Qt::ISODate)); /* a Wednesday */
        const Region::Town port{1, {"Westport"}, "Westshire"};
        Region region;
        const auto add = [&](const char *tag, const QString &name, const char *hours) {
            region.poi(port, tag, {name}, at(0.05 * double(region.index.entries.size() + 1), 0));
            if (*hours) region.index.entries.back().details = {{.poi = 0, .key = "hours", .value = hours}};
        };
        /* more than the results have of a category */
        for (int i = 0; i < 30; i++) add("amenity=restaurant", QString("Bright Closed %1").arg(i), "540-541");
        add("amenity=restaurant", "Bright Unknown", "");
        add("amenity=restaurant", "Bright Day", "3420-3960");
        add("amenity=restaurant", "Bright Always", "0-10080");
        add("leisure=fitness_centre", "Bright 24 Hours Fitness", "540-541");
        RegionPackage package;
        package.timezone = "Europe/London";
        package.build = 2026010101;
        SearchedMap map = mapOf(region);
        map.package = &package;
        PlaceResults results;
        SavedPlace saved;
        const auto find = [&](const char *text) {
            TextRequest request{.text = text, .center = harbour};
            if (!saved.label.isEmpty()) request.saved = {saved};
            results = find_places(request, {&map, 1}, m_words, {});
            QStringList ret;
            for (const FoundPlace &place : results.places) {
                if (place.name.startsWith("Bright")) ret << place.name;
            }
            return ret;
        };
        QCOMPARE(find("restaurant").value(0), "Bright Closed 0");
        QCOMPARE(results.open, OpenFilter::None);
        QCOMPARE(find("restaurant open now"), (QStringList{"Bright Day", "Bright Always", "Bright Unknown"}));
        QCOMPARE(results.open, OpenFilter::Now);
        QVERIFY(results.category && results.category->ids.contains("restaurant"));
        QCOMPARE(find("restaurant 24 hours"), (QStringList{"Bright Always", "Bright Unknown"}));
        QCOMPARE(results.open, OpenFilter::Always);
        /* also for what is found by its name, but not if these words are a part of it */
        QCOMPARE(find("bright closed open now").size(), 30);
        QCOMPARE(find("bright day open now"), QStringList{"Bright Day"});
        QCOMPARE(find("bright 24 hours fitness").value(0), "Bright 24 Hours Fitness");

        /* nothing is open, but they tell when that changes */
        Clock::set(QDateTime::fromString("2026-11-18T23:00:00Z", Qt::ISODate));
        QCOMPARE(find("bright day open now"), QStringList{"Bright Day"});
        QCOMPARE(results.open, OpenFilter::Now);

        /* a map without any hours: nothing is different */
        for (MemoryPlaceIndex::Entry &entry : region.index.entries) entry.details.clear();
        const QStringList all = find("restaurant");
        QCOMPARE(find("restaurant open now"), all);
        QCOMPARE(results.open, OpenFilter::None);
    }

    void namesOfRegions() {
        SearchedMap map = mapOf(m_region);
        m_region.index.asked = [] {};
        const auto find = [&](const char *text, bool exact = false) {
            return find_places(
                {.text = QString::fromUtf8(text), .center = harbour, .exact = exact}, {&map, 1}, m_words, {});
        };
        map.region_names = {QStringLiteral("Provence-Alpes-Côte d'Azur")};
        for (const bool exact : {false, true}) {
            const PlaceResults results = find("millford, provence-alpes-côte d'azur", exact);
            QCOMPARE(describe(results, 1), QStringList{"Millford | Eastshire"});
            QCOMPARE(results.corrected_text, QString());
        }
        /* one name can be the end of another one */
        map.region_names = {QStringLiteral("Britain"), QStringLiteral("Great Britain")};
        for (const char *text : {"millford britain", "millford, great britain", "millford great britain, britain"}) {
            const PlaceResults results = find(text);
            QCOMPARE(describe(results, 1), QStringList{"Millford | Eastshire"});
            QCOMPARE(results.corrected_text, QString());
        }
        /* a region that is called like its largest town */
        map.region_names = {QStringLiteral("Millford")};
        QCOMPARE(find("petrol station in millford").category->place, "Millford");
        QCOMPARE(find("petrol station millford").category->place, "Millford");
        QCOMPARE(describe(find("ashby, millford"), 1), QStringList{"Ashby | Westshire"});
    }

    /** A place that is really called like this is meant, and not what is left without the region */
    void namesThatEndLikeTheRegion() {
        Region region;
        const Region::Town far = region.town("town", {"Farport"}, at(60, 0), "Westshire");
        region.town("hamlet", {"Millford Du"}, at(50, 0), "Westshire");
        region.poi(far, "amenity=cafe", {"Cafe Britain"}, at(59, 0));
        region.poi(far, "amenity=cafe", {"Corner"}, at(1, 0));
        region.poi(far, "shop=clothes", {"Britain Clothes Farport"}, at(60, 1));
        region.street(
            far, {"Long Road"}, at(60, 1),
            {{.number = "9", .position = at(60, 1)}, {.number = "9a", .position = at(60, 2)}});
        SearchedMap map = mapOf(region);
        map.region_names = {QStringLiteral("DU"), QStringLiteral("Britain"), QStringLiteral("A")};
        const auto first = [&](const char *text) {
            const PlaceResults results = find_places({.text = text, .center = harbour}, {&map, 1}, m_words, {});
            if (results.places.empty()) return QString();
            return (results.places[0].address.house_number + u' ' + results.places[0].name).trimmed();
        };
        for (const char *text : {"millford du", "millford, du", "millford d"}) QCOMPARE(first(text), "Millford Du");
        QCOMPARE(first("cafe britain"), "Cafe Britain");
        QCOMPARE(first("millford britain"), "Millford");
        /* it only has all of the words somewhere */
        QCOMPARE(first("farport britain"), "Farport");
        /* a house number, whatever the country is called */
        QCOMPARE(first("long road 9 a"), "9a Long Road");
        QCOMPARE(first("farport, long road 9 a, britain"), "9a Long Road");
    }

    /** Welsh names have small words in the middle, and few people know where to put the hyphens */
    void joinedNames() {
        const SearchWords words =
            SearchWords::load({"en", "cy"}, {"GB"}, QStringLiteral(NAVIT_TEST_CONFIG_DIR "/../search"));
        m_region.index.asked = [] {};
        const SearchedMap map = mapOf(m_region);
        for (const char *text : {"talybont", "tal y bont", "tal-y-bont"}) {
            const PlaceResults results = find_places({.text = text, .center = harbour}, {&map, 1}, words, {});
            QCOMPARE(describe(results), QStringList{"Tal-y-bont | Westshire"});
            QCOMPARE(results.corrected_text, QString());
        }
    }

    /** "ridge e" is still typed: the double letter doesn't make the word "ridge" of it again */
    void singleLetterAtTheEnd() {
        Region region;
        const Region::Town ridge{1, {"Ridge"}, "Westshire"};
        for (int i = 0; i < 150; i++) region.street(ridge, {QStringLiteral("Lane %1").arg(i)}, harbour);
        region.poi(ridge, "amenity=pub", {"Elephant"}, harbour);
        const SearchedMap map = mapOf(region);
        const PlaceResults results = find_places({.text = "ridge e", .center = harbour}, {&map, 1}, m_words, {});
        QVERIFY(describe(results).contains("Elephant | Ridge, Westshire"));
    }

    void nothing() {
        for (const char *text : {"", " ", "?!", "xyzzy", "xyzzy plugh", "w"}) {
            const PlaceResults results = search(QString::fromLatin1(text));
            QVERIFY2(results.places.empty(), text);
            QCOMPARE(results.corrected_text, QString());
            QVERIFY(!results.category);
            QCOMPARE(results.searched, QStringList{"Sampleland"});
        }
        const PlaceResults results = find_places({.text = "westport", .center = harbour}, {}, m_words, {});
        QCOMPARE(results, PlaceResults());
    }

    void limit() {
        QCOMPARE(search({.text = "tesco", .center = harbour, .limit = 2}).places.size(), 2u);
        QCOMPARE(search({.text = "petrol station", .center = harbour, .limit = 2}).places.size(), 2u);
        QVERIFY(search({.text = "tesco", .center = harbour, .limit = 0}).places.empty());
    }

    /** The usual texts are a single question */
    void asksOnlyOnce_data() {
        QTest::addColumn<int>("questions");
        QTest::newRow("westport") << 1;
        QTest::newRow("great market street millford") << 1;
        QTest::newRow("tesco near millford") << 1;
        QTest::newRow("wp1 1aa") << 1;
        QTest::newRow("petrol station near millford") << 2;
        /* the street, its numbers, and the name with the number in it */
        QTest::newRow("99 great market street") << 3;
    }
    void asksOnlyOnce() {
        QFETCH(int, questions);
        QVERIFY(!search(QString::fromLatin1(QTest::currentDataTag())).places.empty());
        QCOMPARE(m_questions, questions);
    }

    /** "ridge end" is Ridgend, but everything there has this word, and the index only gives the first ones */
    void townHidesName() {
        Region region;
        const Region::Town end{3, {"Ridgend"}, "Westshire"};
        for (int i = 0; i < 200; i++) region.street(end, {QStringLiteral("Lane %1").arg(i)}, at(-30, 5));
        region.poi({1, {"Westport"}, "Westshire"}, "amenity=pub", {"Ridge End"}, at(100, 0));
        const SearchedMap map = mapOf(region);
        const PlaceResults results = find_places({.text = "ridge end", .center = harbour}, {&map, 1}, m_words, {});
        QCOMPARE(describe(results, 1), QStringList{"Ridgend | Westshire"});
        QCOMPARE(describe(results).count("Ridge End | Westport, Westshire"), 2);
    }

    /** Whenever the user types on, and at the end of the time */
    void stops() {
        for (const char *text :
             {"westport", "99 great market street", "petrol station near millford", "tesco extra western avenue",
              "3 wp1 2bb", "parking near mount westport castle", "wesport cstle", "xyzzy millfrod",
              "tesco extra westrn avenue"}) {
            const PlaceResults whole = search(QString::fromLatin1(text));
            const int all = m_questions;
            QVERIFY(all > 0);
            for (int last = 1; last <= all; last++) {
                std::atomic<bool> canceled = false;
                int questions = 0;
                m_region.index.asked = [&] { canceled = ++questions == last; };
                const SearchedMap map = mapOf(m_region);
                const TextRequest request{.text = text, .center = harbour};
                QCOMPARE(find_places(request, {&map, 1}, m_words, SearchStop(&canceled)), PlaceResults());
                QCOMPARE(questions, last);
            }
        }
        const PlaceResults late = search({.text = "westport", .center = harbour}, SearchStop().within(0ms));
        QVERIFY(late.places.empty());
        QCOMPARE(m_questions, 0);
        QCOMPARE(late.searched, QStringList{"Sampleland"});

        /* The time is over during the second question, the results of the first one stay. A busy computer may need more
         * time for that one. */
        const SearchedMap map = mapOf(m_region);
        PlaceResults some;
        for (const auto time : {200ms, 2'000ms, 20'000ms}) {
            const auto end = SearchStop::Clock::now() + time;
            int questions = 0;
            bool is_in_time = false;
            m_region.index.asked = [&] {
                if (++questions != 2) return;
                is_in_time = SearchStop::Clock::now() < end;
                while (SearchStop::Clock::now() < end) QTest::qSleep(5);
            };
            some =
                find_places({.text = "3 high street", .center = harbour}, {&map, 1}, m_words, SearchStop(nullptr, end));
            if (is_in_time) break;
        }
        QVERIFY(!some.places.empty());
        QCOMPARE(some.places[0].name, "High Street");
        /* it has the number, only nobody has seen it */
        QCOMPARE(some.places[0].missing_number, QString());
    }

    void severalMaps() {
        Region other;
        other.index.entries.clear();
        const auto town = other.town("town", {"Farport"}, at(80, 0), "Farshire");
        other.poi(town, "shop=supermarket", {"Tesco Farport"}, at(-1, 0));
        other.poi(town, "amenity=fuel", {"Far Fuels"}, at(0.1, 0));
        const SearchedMap maps[] = {mapOf(m_region), mapOf(other, 2, "Farland")};
        const auto find = [&](const char *text) {
            return find_places({.text = text, .center = harbour}, maps, m_words, {});
        };
        m_region.index.asked = [] {};
        QCOMPARE(find("farport").places.at(0).ref, (PlaceRef{MapId{2}, 1}));
        PlaceResults results = find("tesco");
        QCOMPARE(results.places.size(), 4u);
        QCOMPARE(results.searched, (QStringList{"Sampleland", "Farland"}));
        std::set<quint32> found;
        for (const FoundPlace &place : results.places) found.insert(static_cast<quint32>(place.ref.map));
        QCOMPARE(found, (std::set<quint32>{1, 2}));
        QCOMPARE(find("petrol station").places.at(0).name, "Far Fuels");

        other.index.is_broken = true;
        results = find("tesco");
        QCOMPARE(results.places.size(), 3u);
        QCOMPARE(results.searched, QStringList{"Sampleland"});
        QCOMPARE(results.failed, QStringList{"Farland"});
    }

    /** What is close to the border is in both maps, and only once in the results */
    void doublesAtTheBorder() {
        Neighbours both;
        const double strip = 0.05; /* in kilometers */
        both.poi(8, "historic=castle", {"Castell Gorllewin"}, {"Border Castle", "Castell Gorllewin"}, at(strip, 1));
        both.poi(9, "amenity=pub", {"Border Inn"}, {"Border Inn"}, at(-strip, 2));
        /* a whole street, and the pieces of a longer one on both sides */
        both.west.street(both.west_town, {"Border Lane"}, at(strip, 3), {{.number = "1", .position = at(strip, 3)}});
        both.east.street(both.east_town, {"Border Lane"}, at(strip, 3), {{.number = "1", .position = at(strip, 3)}});
        both.west.street(both.west_town, {"Border Road"}, at(-strip, 5));
        both.east.street(both.east_town, {"Border Road"}, at(strip, 5), {{.number = "7", .position = at(1, 5)}});
        /* other places with the same name stay */
        both.west.poi(both.west_town, "amenity=pub", {"Border Inn"}, at(-20, 2));
        both.west.index.entries.back().row.osm = 13;
        std::array maps = both.maps();
        for (int i = 0; i < 2; i++) {
            const auto find = [&](const char *text) {
                return find_places({.text = text, .center = at(-1, 0)}, maps, m_words, {});
            };
            /* the map with the place in its area knows its town, and the names of its language */
            QCOMPARE(describe(find("castell gorllewin")), QStringList{"Castell Gorllewin | Rightford, Eastshire"});
            QCOMPARE(
                describe(find("border inn")),
                (QStringList{"Border Inn | Leftbridge, Westshire", "Border Inn | Leftbridge, Westshire"}));
            PlaceResults results = find("border lane 1");
            QCOMPARE(describe(results), QStringList{"Border Lane 1 | Rightford, Eastshire"});
            QCOMPARE(results.places[0].ref.map, MapId{2});
            QCOMPARE(describe(find("border road")).size(), 1);
            /* only the piece in the other map has the house */
            results = find("border road 7");
            QCOMPARE(describe(results), QStringList{"Border Road 7 | Rightford, Eastshire"});
            /* and they aren't counted twice */
            const PlaceResults pubs = find("pub");
            QCOMPARE(pubs.places.size(), 2u);
            QCOMPARE(pubs.places[0].position, at(-strip, 2));
            std::swap(maps[0], maps[1]);
        }
    }

    /** Each map has the houses of its side, but the middle of the street is the same in both */
    void housesOnBothSidesOfTheBorder() {
        Neighbours both;
        const GeoCoord middle = at(-0.01, 3);
        both.west.street(
            both.west_town, {"Border Lane"}, middle,
            {{.number = "1", .position = at(-0.25, 3), .postcode = "WP1 1AB"},
             {.number = "5", .position = middle, .postcode = "WP1 1AB"}});
        both.east.street(
            both.east_town, {"Border Lane"}, middle,
            {{.number = "5", .position = middle, .postcode = "WP1 1AB"},
             {.number = "9", .position = at(0.25, 3), .postcode = "WP1 1AA"}});
        /* only the other one has numbers at all */
        both.west.street(both.west_town, {"Border Row"}, at(-0.01, 5));
        both.east.street(both.east_town, {"Border Row"}, at(-0.01, 5), {{.number = "9", .position = at(0.25, 5)}});
        both.west.index.postcodes["WP11AB"] = {.name = "WP1 1AB", .position = middle, .town = "Leftbridge"};
        both.east.index.postcodes["WP11AA"] = {.name = "WP1 1AA", .position = at(0.25, 3), .town = "Rightford"};
        std::array maps = both.maps();
        for (int i = 0; i < 2; i++) {
            const auto find = [&](const char *text) {
                return find_places({.text = text, .center = at(1, 0)}, maps, m_words, {});
            };
            for (const char *number : {"1", "5", "9"}) {
                const PlaceResults results = find(qPrintable(QStringLiteral("border lane %1").arg(number)));
                QCOMPARE(
                    describe(results),
                    QStringList{QStringLiteral("Border Lane %1 | Leftbridge, Westshire").arg(number)});
                QCOMPARE(results.places[0].missing_number, QString());
            }
            QCOMPARE(find("border lane 7").places.at(0).missing_number, "7");
            QCOMPARE(describe(find("border row 9")), QStringList{"Border Row 9 | Leftbridge, Westshire"});
            QVERIFY(find("border row").places.at(0).has_numbers);
            QCOMPARE(describe(find("9 wp1 1aa"), 1), QStringList{"Border Lane 9 | Leftbridge, Westshire"});
            QCOMPARE(describe(find("5 wp1 1ab"), 1), QStringList{"Border Lane 5 | Leftbridge, Westshire"});
            std::swap(maps[0], maps[1]);
        }
        /* nobody knows whether a map that breaks has the number */
        bool is_first = true;
        both.east.index.asked = [&] { both.east.index.is_broken = !std::exchange(is_first, false); };
        const PlaceResults results =
            find_places({.text = "border lane 9", .center = at(1, 0), .exact = true}, maps, m_words, {});
        QCOMPARE(results.failed, QStringList{"East"});
        QCOMPARE(results.places.at(0).missing_number, QString());
    }

    /** The town of the text can be in another map than what is searched there */
    void townInAnotherMap() {
        Neighbours both;
        both.west.street(both.west_town, {"High Street"}, at(-10, 0));
        both.east.street(both.east_town, {"High Street"}, at(3, 0));
        both.west.poi(both.west_town, "amenity=fuel", {"West Fuels"}, at(-0.5, 0));
        both.east.poi(both.east_town, "amenity=fuel", {"East Fuels"}, at(6, 0));
        both.west.poi(both.west_town, "amenity=fuel", {"Far West Fuels"}, at(-10, 0));
        const std::array maps = both.maps();
        const auto find = [&](const char *text) {
            return find_places({.text = text, .center = at(-10, 0)}, maps, m_words, {});
        };
        QCOMPARE(describe(find("high street rightford")), QStringList{"High Street | Rightford, Eastshire"});
        const PlaceResults results = find("petrol station near rightford");
        QCOMPARE(results.category.value_or(PlaceResults::Category()).place, "Rightford");
        QStringList names;
        for (const FoundPlace &place : results.places) names += place.name;
        QCOMPARE(names, (QStringList{"East Fuels", "West Fuels", "Far West Fuels"}));
        /* each letter can be the last one of the town */
        QCOMPARE(describe(find("high street rightf")).value(0), "High Street | Rightford, Eastshire");
    }

    /** The first map would make another town of it, but the second one has the right one */
    void correctsForTheOtherMap() {
        Neighbours both;
        both.west.town("village", {"Fenbrook"}, at(-5, 5), "Westshire");
        both.east.town("village", {"Fernbrook"}, at(20, 5), "Eastshire");
        both.west.street(both.west_town, {"Station Road"}, at(-9, 0));
        const std::array maps = both.maps();
        const auto find = [&](const char *text, std::size_t count = 2) {
            return find_places({.text = text, .center = at(-10, 0)}, std::span(maps).first(count), m_words, {});
        };
        QCOMPARE(find("fernbrok", 1).corrected_text, "fenbrook");
        PlaceResults results = find("fernbrok");
        QCOMPARE(results.corrected_text, "fernbrook");
        QCOMPARE(describe(results).value(0), "Fernbrook | Eastshire");
        results = find("fernbrook");
        QCOMPARE(results.corrected_text, QString());
        QCOMPARE(describe(results), QStringList{"Fernbrook | Eastshire"});
        /* no words are left out for the first map either */
        both.east.street(both.east_town, {"Station Road", "Fernbrook Way"}, at(4, 0));
        results = find("station road fernbrook way");
        QCOMPARE(results.corrected_text, QString());
        QCOMPARE(describe(results), QStringList{"Station Road | Rightford, Eastshire"});
    }

    /** "newport, wales" isn't the one in England */
    void regionInTheText() {
        Neighbours both;
        both.west.town("town", {"Newbridge"}, at(-20, 0), "Westshire");
        both.east.town("town", {"Newbridge"}, at(20, 0), "Eastshire");
        both.west.poi(both.west_town, "amenity=fuel", {"West Fuels"}, at(-20, 1));
        both.east.poi(both.east_town, "amenity=fuel", {"East Fuels"}, at(20, 1));
        both.east.poi(both.east_town, "amenity=cafe", {"West Cafe"}, at(20, 2));
        both.east.town("hamlet", {"Eastend"}, at(25, 0), "Eastshire");
        const std::array maps = both.maps();
        for (const double east : {-20, 20}) {
            const auto find = [&](const char *text) {
                return find_places({.text = text, .center = at(east, 0)}, maps, m_words, {});
            };
            QCOMPARE(find("newbridge").places.size(), 2u);
            QCOMPARE(find("newbridge, sampleland").places.size(), 2u);
            QCOMPARE(describe(find("newbridge, west")), QStringList{"Newbridge | Westshire"});
            QCOMPARE(describe(find("newbridge, east, sampleland")), QStringList{"Newbridge | Eastshire"});
            QCOMPARE(find("petrol station newbridge west").places.at(0).name, "West Fuels");
            QCOMPARE(find("petrol station near newbridge, east").places.at(0).name, "East Fuels");
            /* it is only there in the other one */
            QCOMPARE(describe(find("eastend, west")), QStringList{"Eastend | Eastshire"});
            /* the same for a corrected text */
            for (const char *text : {"newbrigde, west", "petrol station newbrigde west"})
                QCOMPARE(find(text).corrected_text, QString(text).replace("brigde", "bridge"));
            QCOMPARE(describe(find("newbrigde, west")), QStringList{"Newbridge | Westshire"});
            QCOMPARE(describe(find("newbrigde, east")), QStringList{"Newbridge | Eastshire"});
            QCOMPARE(find("petrol station newbrigde west").places.at(0).name, "West Fuels");
        }
    }

    /** Close to a border people often name the wrong one, "chester, wales". The region only has a street with this
     * name, and that isn't what they are looking for. */
    void townOutsideOfTheRegionInTheText() {
        Neighbours both;
        both.west.street(both.west_town, {"Rightford Road"}, at(-10, 0), {{.number = "5", .position = at(-10, 0)}});
        both.west.poi(both.west_town, "amenity=pub", {"Rightford"}, at(-10, 1));
        both.west.poi(both.west_town, "amenity=fuel", {"West Fuels"}, at(-10, 2));
        both.east.poi(both.east_town, "amenity=fuel", {"East Fuels"}, at(3, 1));
        both.east.street(both.east_town, {"Rightford Road"}, at(3, 0));
        both.east.street(both.east_town, {"Long Road"}, at(3, 2), {{.number = "5", .position = at(3, 2)}});
        both.west.street(both.west_town, {"Long Road"}, at(-10, 3));
        const std::array maps = both.maps();
        for (const double east : {-10, 3}) {
            const auto find = [&](const char *text) {
                return find_places({.text = text, .center = at(east, 0)}, maps, m_words, {});
            };
            const PlaceResults results = find("rightford, west");
            QCOMPARE(describe(results, 1), QStringList{"Rightford | Eastshire"});
            QCOMPARE(results.places[0].kind, Kind::Town);
            /* but the streets are the ones of the region */
            QCOMPARE(describe(results).count("Rightford Road | Leftbridge, Westshire"), 1);
            QCOMPARE(describe(results).count("Rightford Road | Rightford, Eastshire"), 0);
            QCOMPARE(describe(find("rightford road, west")), QStringList{"Rightford Road | Leftbridge, Westshire"});
            QCOMPARE(find("petrol station near rightford, west").places.at(0).name, "East Fuels");
            QCOMPARE(find("rigthford, west").places.at(0).kind, Kind::Town);
            /* only the other one has the house */
            QVERIFY(describe(find("5 long road, west")).contains("Long Road 5 | Rightford, Eastshire"));
        }
    }

    /** Half of the houses of a code can be in the other map */
    void postcodesOfSeveralMaps() {
        Neighbours both;
        const auto add = [](Region &region, const QString &name, GeoCoord position, const QString &town) {
            region.index.postcodes[QString(name).remove(' ')] = {.name = name, .position = position, .town = town};
        };
        add(both.west, "WP1 1AA", at(0.05, 0), "Leftbridge");
        add(both.east, "WP1 1AA", at(0.05, 0), "Rightford");
        add(both.east, "WP1 1AB", at(1, 0), "Rightford");
        add(both.east, "WP1 1AC", at(2, 0), "Rightford");
        std::array maps = both.maps();
        for (int i = 0; i < 2; i++) {
            const auto find = [&](const char *text) {
                return find_places({.text = text, .center = at(-10, 0)}, maps, m_words, {});
            };
            QCOMPARE(find("wp1 1aa").places.at(0).address.town, "Rightford");
            QVERIFY(meters_between(find("wp1").places.at(0).position, at(1.0167, 0)) < 5);
            std::swap(maps[0], maps[1]);
        }
    }

    /** What is too far away isn't asked for what is nearby, and the closest map comes first */
    void asksOnlyWhatIsClose() {
        Neighbours both;
        both.west.poi(both.west_town, "amenity=fuel", {"West Fuels"}, at(-49, 0));
        const std::array maps = both.maps();
        QStringList asked;
        both.west.index.asked = [&] { asked += "west"; };
        both.east.index.asked = [&] { asked += "east"; };
        const auto find = [&](double east) {
            asked.clear();
            return find_places({.text = "petrol station", .center = at(east, 0), .exact = true}, maps, m_words, {});
        };
        QCOMPARE(find(1).places.size(), 1u);
        const qsizetype first = asked.indexOf("east");
        QVERIFY(first >= 0 && asked.contains("west"));
        const auto count = asked.count("east");
        QVERIFY(find(-200).places.empty());
        QVERIFY(asked.count("east") < count);
    }

    /** A favourite is there instead of the place that it is for */
    void savedPlacesInMaps() {
        Neighbours both;
        both.poi(8, "amenity=cafe", {"Border Cafe"}, {"Border Cafe"}, at(0.05, 1));
        both.east.poi(both.east_town, "amenity=cafe", {"Border Bakery"}, at(4, 1));
        both.east.poi(both.east_town, "amenity=pub", {"Border Arms"}, at(4, 2));
        const std::array maps = both.maps();
        const auto find = [&](const char *text, const QList<SavedPlace> &saved, std::size_t count = 2) {
            return find_places(
                {.text = text, .center = at(-10, 0), .saved = saved}, std::span(maps).first(count), m_words, {});
        };
        const auto countAt = [](const PlaceResults &results, GeoCoord position) {
            return std::ranges::count_if(
                results.places, [&](const FoundPlace &place) { return meters_between(place.position, position) < 70; });
        };
        /* saved from the results: with its address, and nearly the same position */
        QList<SavedPlace> saved = {{"Border Cafe, Rightford", at(0.051, 1)}};
        PlaceResults results = find("border", saved);
        QCOMPARE(results.places.size(), 3u);
        QCOMPARE(results.places[0].kind, Kind::Saved);
        QCOMPARE(results.places[0].name, "Border Cafe, Rightford");
        QCOMPARE(countAt(results, at(0.05, 1)), 1);
        /* its address doesn't make it worse */
        const PlaceResults long_label =
            find("border c", {{"Border Cafe, 1 Long Street, WP1 1AA Rightford", at(20, 1)}});
        const PlaceResults short_label = find("border c", {{"Border Cafe", at(20, 1)}});
        QCOMPARE(long_label.places.at(0).kind, short_label.places.at(0).kind);
        /* set by hand on the map, with the same name */
        saved = {{"Border Bakery", at(4.04, 1)}};
        results = find("border bakery", saved);
        QCOMPARE(results.places.size(), 1u);
        QCOMPARE(results.places[0].saved, 0);
        QCOMPARE(results.places[0].position, at(4.04, 1));
        /* something else that is only close to it */
        saved = {{"Border Meeting", at(4.04, 2)}};
        QCOMPARE(countAt(find("border", saved), at(4, 2)), 2);

        /* the place has several rows: the pieces of a street, or a shop and its building */
        for (int i = 0; i < 3; i++) both.west.street(both.west_town, {"Long Street"}, at(-10, 0.1 * i));
        for (int i = 0; i < 3; i++) both.west.poi(both.west_town, "shop=supermarket", {"Tesco"}, at(-10, 0.02 * i));
        for (const auto &[text, label] : {std::pair("long street", "Long Street, Leftbridge"), {"tesco", "Tesco"}}) {
            for (int i = 0; i < 3; i++) {
                const GeoCoord position = at(-10, (label[0] == 'T' ? 0.02 : 0.1) * i);
                results = find(text, {{label, position}});
                QCOMPARE(describe(results), QStringList{label});
                QCOMPARE(results.places[0].position, position);
            }
        }

        /* the two that fit best, and not the first ones */
        saved = {
            {"Old Border Post", at(-300, 0)},
            {"Our Border Hut", at(-300, 1)},
            {"Border", at(-9, 0)},
            {"Border Shop", at(-9, 1)}};
        results = find("border", saved);
        QCOMPARE(results.places.at(0).name, "Border");
        QCOMPARE(results.places.at(1).name, "Border Shop");
        QCOMPARE(std::ranges::count(results.places, Kind::Saved, &FoundPlace::kind), 2);
        /* without any map */
        results = find("border shop", saved, 0);
        QCOMPARE(describe(results), QStringList{"Border Shop"});
        QVERIFY(results.is_complete);
    }

    /** With several maps there are more questions where it can be cancelled */
    void stopsWithSeveralMaps() {
        Neighbours both;
        both.west.street(both.west_town, {"High Street"}, at(-10, 0), {{.number = "3", .position = at(-10, 0)}});
        both.east.street(both.east_town, {"High Street"}, at(3, 0), {{.number = "3", .position = at(3, 0)}});
        both.poi(8, "amenity=fuel", {"Border Fuels"}, {"Border Fuels"}, at(0, 0));
        const std::array maps = both.maps();
        for (const char *text :
             {"3 high street", "petrol station near rightford", "high street rihgtford", "xyzzy high street"}) {
            const auto ask = [&](const std::function<void()> &asked, const SearchStop &stop) {
                both.west.index.asked = both.east.index.asked = asked;
                return find_places({.text = text, .center = harbour}, maps, m_words, stop);
            };
            int all = 0;
            QVERIFY(!ask([&] { all++; }, {}).places.empty());
            for (int last = 1; last <= all; last++) {
                std::atomic<bool> canceled = false;
                int questions = 0;
                QCOMPARE(ask([&] { canceled = ++questions == last; }, SearchStop(&canceled)), PlaceResults());
                QCOMPARE(questions, last);
            }
            /* one of them breaks at each point, and what the other one has stays */
            for (int last = 1; last <= all; last++) {
                int questions = 0;
                const PlaceResults results = ask([&] { both.east.index.is_broken = ++questions >= last; }, {});
                both.east.index.is_broken = false;
                QVERIFY(results.searched.contains("West"));
                if (last == 1) QVERIFY(!results.places.empty());
                if (last < all) QCOMPARE(results.failed, QStringList{"East"});
            }
        }
    }

    /** What strangers have written, and what is typed */
    void anyText() {
        Region region;
        const Region::Town port{1, {"Westport"}, "Westshire"};
        /* Not larger, because the index of the tests splits all names again for each question */
        const QString long_name = QStringLiteral("long name / ").repeated(1'000);
        QStringList many;
        for (int i = 0; i < 300; i++) many += QStringLiteral("Long Name %1/%1").arg(i);
        for (int i = 0; i < 100; i++) {
            region.street(port, {long_name}, at(0, i * 0.001), {{.number = QString(10'000, '1')}, {.number = "1-"}});
            region.street(
                port, many, at(0, i * 0.001), {{.number = "99999999999-1"}, {.number = "-"}, {.number = "/"}});
        }
        region.street(port, {"<b>Long</b>\nName"}, at(0, 0));
        region.street(port, {"", "///"}, at(0, 0));
        region.index.entries.back().row.context = {"long name"};
        region.poi(port, "", {QString(QChar(0xD800))}, at(0, 0));
        const SearchedMap map = mapOf(region);
        const auto find = [&](const QString &text) {
            return find_places({.text = text, .center = harbour}, {&map, 1}, m_words, {});
        };
        QElapsedTimer timer;
        timer.start();
        QVERIFY(!find("long name").places.empty());
        QVERIFY(!find("1 long name").places.empty());
        QVERIFY(find(QString(10'000, 'a')).places.empty());
        find(QStringLiteral("long ").repeated(2'000));
        find(QStringLiteral("a, ").repeated(500) + "uk");
        find(QStringLiteral("parking near ").repeated(100));
        find(QString(QChar(0xDC00)) + " long " + QChar(0xD800));
        find(QStringLiteral("99999999999999999999 long name"));
        /* It takes 1 to 2 s, but with ThreadSanitizer on a busy computer more than 20 s */
        QVERIFY2(timer.elapsed() < 120'000, qPrintable(QString::number(timer.elapsed())));
    }

    /** It can be where somebody lives */
    void textIsNotLogged() {
        messages.clear();
        const auto before = qInstallMessageHandler(
            [](QtMsgType, const QMessageLogContext &, const QString &message) { messages += message; });
        for (const char *text :
             {"3 high street westport", "xyzzy westport", "wp1 1aa", "parking near xyzzy", "51.5, -3.2",
              "wesport cstle", "xyzzy millfrod"})
            search(QString::fromLatin1(text));
        qInstallMessageHandler(before);
        QCOMPARE(messages, QStringList());
    }
};

QTEST_GUILESS_MAIN(TestPlaceSearch)
#include "testPlaceSearch.moc"
