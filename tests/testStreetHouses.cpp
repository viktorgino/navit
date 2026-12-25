/**
 * @file
 * @brief All numbers of a street: their order, what the user types there, and find_street_houses()
 *
 * All places are invented. With files it is in testPackageIndex.cpp, and in the background in testTextSearch.cpp.
 */

#include <array>
#include <limits>
#include <random>

#include <QSet>
#include <QTest>

#include "core/house_numbers.h"
#include "core/query_parser.h"
#include "core/street_houses.h"
#include "place_index_fixture.h"

namespace {

using Type = PlaceIndex::Type;
using House = StreetHouses::House;

constexpr GeoCoord harbour{51.5, -3.2};

/** @return A position in meters from the harbour */
GeoCoord at(double east, double north = 0) {
    return {.lat = harbour.lat + north / 111'195, .lng = harbour.lng + east / 69'200};
}

/** @brief An index with streets, and the map for it */
struct Region {
    MemoryPlaceIndex index;
    RegionPackage package;
    quint32 map_id = 1;
    QString name = QStringLiteral("Sampleland");

    qint64 town(const QString &town, GeoCoord position = harbour) {
        return index.add({.type = Type::Place, .names = {town}, .position = position}).row.id;
    }
    /** @param houses Their numbers, and how many meters they are in the east of the harbour */
    PlaceIndex::Row street(
        qint64 town, const QString &district, const QStringList &names, GeoCoord middle,
        std::vector<PlaceIndex::House> houses) {
        MemoryPlaceIndex::Entry &entry = index.add(
            {.type = Type::Street,
             .names = names,
             .district = district,
             .town = town ? index.entries[static_cast<std::size_t>(town - 1)].row.names.front() : QString(),
             .town_id = town,
             .county = QStringLiteral("Westshire"),
             .country = QStringLiteral("GB"),
             .position = middle,
             .has_numbers = !houses.empty()});
        entry.houses = std::move(houses);
        if (town) entry.towns = {town};
        return entry.row;
    }
    /** @param from, to In meters from the harbour to the east */
    void setArea(double from, double to) {
        const GeoCoord a = at(from, -50'000), b = at(to, 50'000);
        package.area = {{{{a.lat, a.lng}, {a.lat, b.lng}, {b.lat, b.lng}, {b.lat, a.lng}, {a.lat, a.lng}}}};
    }
    SearchedMap map() const {
        SearchedMap ret{MapId{map_id}, &index, name};
        if (!package.area.empty()) ret.package = &package;
        return ret;
    }
    /** @return The street as the search has found it */
    FoundPlace found(const PlaceIndex::Row &row) const {
        FoundPlace ret;
        ret.kind = FoundPlace::Kind::Street;
        ret.ref = {MapId{map_id}, row.id};
        ret.name = row.names.front();
        ret.address.street = ret.name;
        ret.address.district = row.district;
        ret.address.town = row.town;
        ret.town_row = row.town_id;
        ret.position = row.position;
        ret.has_numbers = row.has_numbers;
        return ret;
    }
};

/** @return Houses with these numbers, one every 10 m */
std::vector<PlaceIndex::House> row_of_houses(int first, int last, int step, double east, double north = 0) {
    std::vector<PlaceIndex::House> ret;
    for (int number = first; number <= last; number += step)
        ret.push_back({.number = QString::number(number), .position = at(east + number * 10, north)});
    return ret;
}

QStringList numbers(const StreetHouses &found) {
    QStringList ret;
    for (const House &house : found.houses) ret += house.number + (house.estimated ? "~" : "");
    return ret;
}

/** A list as find_street_houses() makes it, only of numbers */
std::vector<House> list_of(const QStringList &texts) {
    Region region;
    std::vector<PlaceIndex::House> houses;
    for (const QString &text : texts) {
        const bool is_estimated = text.startsWith('~');
        houses.push_back(
            {.number = text.mid(is_estimated ? 1 : 0),
             .position = at(static_cast<double>(houses.size()) * 60),
             .estimated = is_estimated});
    }
    const auto row = region.street(0, {}, {"High Street"}, harbour, std::move(houses));
    const SearchedMap map = region.map();
    return find_street_houses({.street = region.found(row)}, {&map, 1}, {}, {}).houses;
}

}  // namespace

class TestStreetHouses : public QObject {
    Q_OBJECT

    const SearchWords m_words = SearchWords::load({"en"}, {"GB"}, QStringLiteral(NAVIT_TEST_CONFIG_DIR "/../search"));

    StreetHouses find(const FoundPlace &street, std::span<const SearchedMap> maps, const SearchStop &stop = {}) const {
        return find_street_houses({.street = street}, maps, m_words, stop);
    }
    StreetHouses find(const Region &region, const PlaceIndex::Row &row, const SearchStop &stop = {}) const {
        const SearchedMap map = region.map();
        return find(region.found(row), {&map, 1}, stop);
    }

   private slots:
    void order() {
        const QStringList sorted = {
            "0",
            "1",
            "2",
            "2a",
            "2b",
            "3",
            "9",
            "10",
            "10a",
            "10-12",
            "12",
            "12a",
            "12-14",
            "14",
            "14a-16",
            "14-16",
            "99",
            "100",
            "99999999999999999998",
            "99999999999999999999",
            "100000000000000000000",
            "flat 2",
            "flat 10",
            "the lodge"};
        QStringList keys;
        for (const QString &number : sorted) keys += normalised_house_number(number);
        for (qsizetype a = 0; a < keys.size(); a++) {
            for (qsizetype b = 0; b < keys.size(); b++) {
                const int order = compare_house_numbers(keys[a], keys[b]);
                QVERIFY2((order < 0) == (a < b) && (order > 0) == (a > b), qPrintable(sorted[a] + " and " + sorted[b]));
            }
        }
        QCOMPARE(compare_house_numbers(u"", u""), 0);
        QVERIFY(compare_house_numbers(u"", u"1") < 0);
        /* they are the same number, but two texts must never be equal */
        QVERIFY(compare_house_numbers(u"01", u"1") != 0);
    }

    /** Sorting needs an order that has no contradictions, also for nonsense */
    void orderOfAnyTexts() {
        std::mt19937 random(1);
        const QString letters = QStringLiteral("0012a b-;/,\u0661\u00e9");
        const auto text = [&] {
            QString ret;
            for (auto i = random() % 6; i; i--) ret += letters[random() % static_cast<unsigned>(letters.size())];
            return ret;
        };
        const auto sign = [](int value) { return (value > 0) - (value < 0); };
        for (int i = 0; i < 100'000; i++) {
            const QString a = text(), b = text(), c = text();
            const int ab = sign(compare_house_numbers(a, b)), bc = sign(compare_house_numbers(b, c));
            QCOMPARE(sign(compare_house_numbers(b, a)), -ab);
            QCOMPARE(ab == 0, a == b);
            if (ab <= 0 && bc <= 0) QVERIFY(compare_house_numbers(a, c) <= 0);
        }
    }

    void textsAreAtTheEnd() {
        const auto names = [](const std::vector<House> &houses) {
            QStringList ret;
            for (const House &house : houses) ret += house.number;
            return ret;
        };
        QCOMPARE(
            names(list_of(
                {"Unit 12", "14-16", "10", "Flat 1;Flat 2", "2A", "1", "", "  ", "12 a", "Unit 2", "2", "12", "\u0663",
                 "120"})),
            (QStringList{
                "1", "2", "2A", "\u0663", "10", "12", "12 a", "14-16", "120", "Flat 1;Flat 2", "Unit 2", "Unit 12"}));
    }

    void filter_data() {
        QTest::addColumn<QString>("typed");
        QTest::addColumn<QStringList>("left");
        QTest::addColumn<QStringList>("meant");
        QTest::newRow("nothing") << "" << QStringList{"*"} << QStringList();
        QTest::newRow("spaces") << "  " << QStringList{"*"} << QStringList();
        QTest::newRow("1") << "1"
                           << QStringList{"1", "10-14", "12", "12a", "14; 16; 18", "120", "1200", "Flat 1;Flat 2"}
                           << QStringList{"1"};
        QTest::newRow("12") << "12" << QStringList{"10-14", "12", "12a", "120", "1200"} << QStringList{"10-14", "12"};
        QTest::newRow("12a") << "12A" << QStringList{"12a"} << QStringList{"12a"};
        QTest::newRow("12 a") << " 12 a " << QStringList{"12a"} << QStringList{"12a"};
        QTest::newRow("16") << "16" << QStringList{"14; 16; 18"} << QStringList{"14; 16; 18"};
        QTest::newRow("a word") << "flat" << QStringList{"Flat 1;Flat 2"} << QStringList();
        QTest::newRow("in the middle") << "lodge" << QStringList{"Unit 3, The Lodge"} << QStringList();
        QTest::newRow("several words") << "unit 3 the" << QStringList{"Unit 3, The Lodge"} << QStringList();
        QTest::newRow("everything") << "Unit 3 The Lodge" << QStringList{"Unit 3, The Lodge"}
                                    << QStringList{"Unit 3, The Lodge"};
        QTest::newRow("no word") << "nit" << QStringList() << QStringList();
        QTest::newRow("missing") << "47" << QStringList() << QStringList();
        QTest::newRow("signs") << "%_*" << QStringList() << QStringList();
        QTest::newRow("huge") << "99999999999999999999999" << QStringList() << QStringList();
    }
    void filter() {
        QFETCH(QString, typed);
        QFETCH(QStringList, left);
        QFETCH(QStringList, meant);
        const QStringList all = {
            "1", "2", "10-14", "12", "12a", "14; 16; 18", "120", "1200", "Flat 1;Flat 2", "Unit 3, The Lodge"};
        const std::vector<House> houses = list_of(all);
        QCOMPARE(std::ssize(houses), all.size());
        const HouseFilter filter(typed);
        QStringList matching, exact;
        for (const House &house : houses) {
            if (filter.matches(house)) matching += house.number;
            if (filter.isMeant(house)) exact += house.number;
        }
        QCOMPARE(matching, left == QStringList{"*"} ? all : left);
        QCOMPARE(exact, meant);
    }

    /** All of these are in real maps */
    void severalNumbersInOneEntry_data() {
        QTest::addColumn<QString>("entry");
        QTest::addColumn<QStringList>("meant");   /* it is one of the houses */
        QTest::addColumn<QStringList>("between"); /* it is shown, but the page says that it isn't in the map */
        QTest::addColumn<QStringList>("others");
        const auto row = [](const char *entry, const QStringList &meant, const QStringList &between,
                            const QStringList &others) { QTest::newRow(entry) << entry << meant << between << others; };
        row("13 & 15", {"13", "15"}, {}, {"14", "16", "5"});
        row("10&12", {"10", "12"}, {}, {"11"});
        row("2, 8 & 14", {"2", "8", "14"}, {}, {"3", "4", "28"});
        row("1 to 8", {"1", "3", "8"}, {}, {"9"});
        row("18 to 20", {"18", "20"}, {"19"}, {"17", "21"});
        row("51-49", {"49", "51"}, {"50"}, {"48", "52"});
        row("121-120", {"120", "121"}, {}, {"119"});
        row("29-31", {"29", "31"}, {"30"}, {"28", "32", "29a"});
        row("1\u20133", {"1", "3"}, {"2"}, {"4"});
        row("100 - 98", {"98", "100"}, {"99"}, {"97"});
        row("92  90", {"90", "92"}, {}, {"91", "9290"});
        row("55-57a", {"55", "57", "57A"}, {"56"}, {"55a", "58"});
        row("11B-11C", {"11b", "11c"}, {"11"}, {"11a", "11d", "12"});
        row("6a-6d", {"6a", "6b", "6d"}, {"6"}, {"6e", "7"});
        row("87 A-E", {"87a", "87c", "87e"}, {"87"}, {"87f"});
        row("14A/B", {"14a", "14b"}, {"14"}, {"14c"});
        row("19-19A", {"19", "19a"}, {}, {"19b"});
        row("259a,259b", {"259a", "259b"}, {"259"}, {"260"});
        row("1, Spring Gardens", {"1"}, {}, {"2"});
        row("402. 403", {"402", "403"}, {}, {"401"});
        /* 113 to 115, but nobody knows that */
        row("113-5", {"113"}, {}, {"5", "50"});
        row("12bis", {"12bis"}, {"12"}, {"13"});
        /* the 4 of another street, and the one of a floor */
        row("4 New Buildings", {}, {"4"}, {"5"});
        row("4-6 Unit 2", {}, {"4"}, {"2"});
        row("4th Floor", {}, {"4"}, {"5"});
        row("1-", {}, {"1"}, {"2"});
        row("99999999999-1", {}, {}, {"1", "5"});
    }
    void severalNumbersInOneEntry() {
        QFETCH(QString, entry);
        QFETCH(QStringList, meant);
        QFETCH(QStringList, between);
        QFETCH(QStringList, others);
        const std::vector<House> houses = list_of({entry});
        QCOMPARE(houses.size(), 1u);
        for (const QString &typed : meant + between + others) {
            const HouseFilter filter(typed);
            QVERIFY2(filter.isMeant(houses[0]) == meant.contains(typed), qPrintable(typed));
            QVERIFY2(filter.matches(houses[0]) != others.contains(typed), qPrintable(typed));
        }
    }

    /** While the user types nothing disappears that can still be the right one */
    void filterForEachLetter() {
        const std::vector<House> houses = list_of({"13 & 150", "9-121", "3, 45b"});
        const auto left = [&](const char *typed) {
            QStringList ret;
            for (const House &house : houses) {
                if (HouseFilter(typed).matches(house)) ret += house.number;
            }
            return ret;
        };
        QCOMPARE(left("15"), (QStringList{"9-121", "13 & 150"}));
        QCOMPARE(left("150"), QStringList{"13 & 150"});
        QCOMPARE(left("4"), QStringList{"3, 45b"});
        QCOMPARE(left("45b"), QStringList{"3, 45b"});
    }

    void closest_data() {
        QTest::addColumn<QStringList>("houses");
        QTest::addColumn<QString>("typed");
        QTest::addColumn<QString>("near");
        const QStringList both = {"41", "42", "43", "44", "45", "46", "48", "50", "55"};
        QTest::newRow("same side") << both << "47" << "45";
        QTest::newRow("same side further away") << QStringList{"40", "46", "48", "53"} << "47" << "53";
        QTest::newRow("even") << both << "52" << "50";
        QTest::newRow("behind the end") << both << "61" << "55";
        QTest::newRow("before the first one") << both << "1" << "41";
        QTest::newRow("lower one of two") << QStringList{"41", "49"} << "45" << "41";
        QTest::newRow("with a letter") << both << "45c" << "45";
        QTest::newRow("house with a letter") << QStringList{"45a", "46"} << "47" << "45a";
        QTest::newRow("only odd numbers") << QStringList{"1", "3", "5", "7"} << "4" << "3";
        QTest::newRow("range") << QStringList{"30-36", "50"} << "38" << "30-36";
        QTest::newRow("beginning of a range") << QStringList{"2", "14-18"} << "12" << "14-18";
        QTest::newRow("several") << QStringList{"2", "14; 16; 30"} << "28" << "14; 16; 30";
        QTest::newRow("beside a range of the other side") << QStringList{"28", "29-31", "33"} << "30" << "28";
        QTest::newRow("and") << QStringList{"2", "13 & 15"} << "17" << "13 & 15";
        QTest::newRow("falling range") << QStringList{"2", "51-49"} << "47" << "51-49";
        QTest::newRow("too far") << QStringList{"1", "3"} << "101" << "";
        QTest::newRow("no numbers") << QStringList{"Flat 1", "Unit 45"} << "47" << "";
        QTest::newRow("words with a number") << QStringList{"4th Floor", "6 Priory Court", "11"} << "5" << "11";
        QTest::newRow("12bis") << QStringList{"12bis", "20"} << "14" << "12bis";
        QTest::newRow("a word") << both << "lodge" << "";
        QTest::newRow("nothing") << both << "" << "";
        QTest::newRow("huge") << both << "4700000000000000000047" << "";
        QTest::newRow("mapped one first") << QStringList{"~45", "49"} << "47" << "49";
        QTest::newRow("closer estimated one") << QStringList{"~45", "51"} << "47" << "45";
        QTest::newRow("no houses") << QStringList() << "47" << "";
    }
    void closest() {
        QFETCH(QStringList, houses);
        QFETCH(QString, typed);
        QFETCH(QString, near);
        const std::vector<House> list = list_of(houses);
        const auto found = HouseFilter(typed).closest(list);
        QCOMPARE(found ? list[*found].number : QString(), near);
    }

    /** The index has a row for each district, the numbers go on from one to the next */
    void severalRowsOfAStreet() {
        Region region;
        const qint64 town = region.town("Westport");
        const auto first =
            region.street(town, "Castle", {"Newport Road", "Heol Casnewydd"}, at(150), row_of_houses(1, 30, 1, 0));
        region.street(town, "Harbour", {"Newport Rd"}, at(1'400), row_of_houses(31, 200, 1, 0));
        /* only this one is so far away from the first one, but the second one is between them */
        region.street(town, "Hill", {"Newport Road"}, at(2'350), row_of_houses(201, 260, 1, 0));
        /* a piece without houses, and another street */
        region.street(town, "Hill", {"Newport Road"}, at(2'500), {});
        region.street(town, "Hill", {"Newport Road West"}, at(2'500), row_of_houses(501, 510, 1, 0));
        region.street(town, "Hill", {"Old Newport Road"}, at(300), row_of_houses(501, 510, 1, 0));
        for (const auto &row : {first, region.index.entries[2].row, region.index.entries[3].row}) {
            const StreetHouses found = find(region, row);
            QVERIFY(found.is_known && found.is_complete);
            QCOMPARE(found.streets.size(), 4u);
            QCOMPARE(found.streets[0].ref.row, row.id);
            QCOMPARE(found.houses.size(), 260u);
            for (int i = 0; i < 260; i++)
                QCOMPARE(found.houses[static_cast<std::size_t>(i)].key, QString::number(i + 1));
        }
    }

    /** All roads of Westport have the words of Westport Road, and an index only returns some of them */
    void townInTheName() {
        Region region;
        const qint64 town = region.town("Westport");
        for (int i = 0; i < 600; i++)
            region.street(town, {}, {QStringLiteral("Garden Road %1").arg(i)}, at(10'000 + i), {});
        const auto row = region.street(
            town, "Castle", {"Westport Road", "Heol Porth Gorllewin"}, at(150), row_of_houses(1, 30, 1, 0));
        region.street(town, "Harbour", {"Westport Rd"}, at(1'000), row_of_houses(31, 100, 1, 0));
        /* further away, but beside the last house of the second one */
        region.street(town, "Hill", {"Heol Porth Gorllewin"}, at(2'100), row_of_houses(110, 120, 1, 0));
        region.street(town, "Hill", {"Eastport Road"}, at(200), row_of_houses(501, 502, 1, 0));
        region.street(town, "Hill", {"Westport Road"}, at(5'000), row_of_houses(1, 9, 1, 5'000));
        for (MemoryPlaceIndex::Entry &entry : region.index.entries) entry.row.context = {"Westport"};
        const auto &entries = region.index.entries;
        for (const auto &one : {row, entries[602].row}) {
            const StreetHouses found = find(region, one);
            QVERIFY(found.is_known && found.is_complete);
            QCOMPARE(found.streets.at(0).ref.row, one.id);
            QCOMPARE(found.streets[0].address.district, one.district);
            /* only the first one tells that the third one is the same street in another language */
            QCOMPARE(found.houses.size(), one.names.size() == 2 ? 111u : 100u);
            QCOMPARE(found.placeOf(found.houses[0]).name, one.names.front());
        }
        /* and there are too many streets around it. What the user has chosen is there nevertheless. */
        region.index.most_around = 0;
        const StreetHouses found = find(region, row);
        QVERIFY(found.is_known && !found.is_complete);
        QCOMPARE(found.houses.size(), 30u);
        const FoundPlace place = found.placeOf(found.houses[0]);
        QCOMPARE(place.name, "Westport Road");
        QCOMPARE(place.address.house_number, "1");
        QCOMPARE(place.address.district, "Castle");
        QCOMPARE(place.kind, FoundPlace::Kind::House);
    }

    /** Two different streets beside each other had one name before, and the map still has it for both */
    void differentStreetsWithASharedName() {
        Region region;
        const qint64 town = region.town("Westport");
        const auto docks =
            region.street(town, {}, {"Docks Way", "Cilgant y Maes"}, at(0), {{.number = "2", .position = at(20)}});
        const auto crescent =
            region.street(town, {}, {"Field Crescent", "Cilgant y Maes"}, at(100), row_of_houses(1, 50, 1, 0));
        const auto sign = region.street(town, {}, {"Cilgant y Maes"}, at(150), {{.number = "60", .position = at(150)}});
        const auto names = [](const StreetHouses &found) {
            QSet<QString> ret;
            for (const House &house : found.houses) ret += found.placeOf(house).name;
            return ret;
        };
        StreetHouses found = find(region, docks);
        QCOMPARE(numbers(found), (QStringList{"2", "60"}));
        /* This piece only has the other name on its signs, so there is no "Docks Way 60" */
        QCOMPARE(found.placeOf(found.houses[0]).name, "Docks Way");
        QCOMPARE(found.placeOf(found.houses[1]).name, "Cilgant y Maes");
        found = find(region, crescent);
        QCOMPARE(found.houses.size(), 51u);
        QCOMPARE(names(found), (QSet<QString>{"Field Crescent", "Cilgant y Maes"}));
        /* who has typed the name of both gets both, each house has an address that exists */
        found = find(region, sign);
        QCOMPARE(found.houses.size(), 51u);
        QCOMPARE(names(found), QSet<QString>{"Cilgant y Maes"});
        QCOMPARE(found.placeOf(found.houses[0]).other_name, "Field Crescent");
    }

    /** One street after the other along a main road, each one has its own numbers */
    void numberOfTheRoad() {
        Region region;
        const qint64 town = region.town("Westport");
        const auto high = region.street(town, {}, {"High Street", "A4161"}, at(0), row_of_houses(1, 20, 1, 0));
        region.street(town, {}, {"Castle Street", "A4161"}, at(100), row_of_houses(1, 20, 2, 250));
        const auto road = region.street(town, {}, {"A4161"}, at(150), row_of_houses(100, 101, 1, 0));
        region.street(town, {}, {"A4161"}, at(300), row_of_houses(102, 103, 1, 0));
        QCOMPARE(find(region, high).houses.size(), 20u);
        /* the user has typed the number of the road */
        FoundPlace street = region.found(high);
        street.name = "A4161";
        street.other_name = "High Street";
        const SearchedMap map = region.map();
        QCOMPARE(find(street, {&map, 1}).houses.size(), 20u);
        /* and here it is the only name */
        QCOMPARE(numbers(find(region, road)), (QStringList{"100", "101", "102", "103"}));
    }

    /** Several villages belong to a town, and each one has its Main Street */
    void sameNameInTheNextVillage() {
        Region region;
        const qint64 town = region.town("Westport"), other = region.town("Millford", at(400));
        const auto row = region.street(town, "Castle", {"Main Street"}, at(0), row_of_houses(1, 20, 1, 0));
        /* far away in the same town */
        region.street(town, "Hill", {"Main Street"}, at(5'000), row_of_houses(21, 30, 1, 5'000));
        /* so close that the last house of one is beside the first one of the other, but each of them begins with 1 */
        region.street(town, "Harbour", {"Main Street"}, at(1'200), row_of_houses(1, 100, 1, 250));
        /* in the next town */
        region.street(other, {}, {"Main Street"}, at(400), row_of_houses(21, 30, 1, 0));
        /* a farm at the border between them, nobody knows the town */
        region.street(0, {}, {"Main Street"}, at(700), row_of_houses(41, 50, 1, 0));
        StreetHouses found = find(region, row);
        QCOMPARE(found.streets.size(), 1u);
        QCOMPARE(found.houses.size(), 20u);
        found = find(region, region.index.entries[3].row);
        QCOMPARE(found.houses.size(), 10u);
        found = find(region, region.index.entries[4].row);
        QCOMPARE(found.houses.size(), 100u);
        QCOMPARE(found.streets[0].address.district, "Harbour");
        found = find(region, region.index.entries[5].row);
        QCOMPARE(numbers(found).first(), "21");
        QCOMPARE(found.houses.size(), 10u);
    }

    /** In several rows, or for a building and its entrance */
    void sameHouseTwice() {
        Region region;
        const qint64 town = region.town("Westport");
        const auto row = region.street(
            town, "Castle", {"High Street"}, at(0),
            {{.number = "1", .position = at(0)},
             {.number = "2", .position = at(20), .estimated = true},
             {.number = "3", .position = at(40), .estimated = true},
             {.number = "3", .position = at(43), .postcode = "WP1 1AA", .estimated = true},
             {.number = "12A", .position = at(100)}});
        region.street(
            town, "Harbour", {"High St"}, at(150),
            {{.number = "1", .position = at(10)},
             {.number = "2", .position = at(60)},
             {.number = "12 a", .position = at(103)},
             {.number = "12", .position = at(100)}});
        const StreetHouses found = find(region, row);
        QCOMPARE(numbers(found), (QStringList{"1", "2", "3~", "12", "12A"}));
        QCOMPARE(found.houses[1].position, at(60));
        for (const House &house : found.houses) QCOMPARE(house.hint, QString());
    }

    /** Two houses in one street really can have the same number, then something has to tell them apart */
    void sameNumberSomewhereElse() {
        Region region;
        const qint64 town = region.town("Westport");
        const auto row = region.street(
            town, "Castle", {"High Street"}, at(0),
            {{.number = "1", .position = at(0), .postcode = "WP1 1AA"},
             {.number = "1", .position = at(200), .postcode = "WP1 1AB"},
             {.number = "2", .position = at(10), .postcode = "WP1 1AA"},
             {.number = "4", .position = at(20)},
             {.number = "6", .position = at(0)},
             {.number = "6", .position = at(100)}});
        region.street(town, "Harbour", {"High Street"}, at(300), {{.number = "4", .position = at(300)}});
        const StreetHouses found = find(region, row);
        QStringList texts;
        for (const House &house : found.houses) texts += house.number + ' ' + house.hint;
        /* nobody can tell what is different with the last ones */
        QCOMPARE(texts, (QStringList{"1 WP1 1AA", "1 WP1 1AB", "2 ", "4 Castle", "4 Harbour", "6 ", "6 "}));
        QCOMPARE(found.placeOf(found.houses[4]).address.district, "Harbour");
    }

    /** Several rows of houses in a village only have the name of one street. The postcodes tell them apart, but an
     * error in the map isn't another house. */
    void sameNumberWithOtherPostcodes() {
        Region region;
        const auto row = region.street(
            region.town("Westport"), {}, {"High Street"}, at(0),
            {{.number = "1", .position = at(0), .postcode = "WP1 1AA"},
             {.number = "1", .position = at(40), .postcode = "WP1 1AB"},
             {.number = "1", .position = at(80)},
             {.number = "2", .position = at(0), .postcode = "WP1 1AA"},
             {.number = "2", .position = at(40), .postcode = "WP1 1AA"},
             {.number = "3", .position = at(0), .postcode = "WP1 1AA"},
             {.number = "3", .position = at(10), .postcode = "WP1 1AB"}});
        QStringList texts;
        for (const House &house : find(region, row).houses) texts += house.number + ' ' + house.hint;
        QCOMPARE(texts, (QStringList{"1 WP1 1AA", "1 WP1 1AB", "2 ", "3 "}));
    }

    /** Each package has the houses on its side, and some that both have */
    void overTheBorder() {
        Region west, east;
        west.setArea(-20'000, 500);
        east.setArea(500, 20'000);
        east.map_id = 2;
        east.name = "Eastland";
        const qint64 left = west.town("Leftbridge", at(-1'000));
        for (int i = 0; i < 5; i++) east.town("Corner", at(9'000));
        const qint64 right = east.town("Rightford", at(1'500));
        auto houses = row_of_houses(1, 60, 1, 0);
        houses.push_back({.number = "54", .position = at(541), .estimated = true});
        const auto west_row = west.street(left, {}, {"Border Lane"}, at(300), houses);
        houses = row_of_houses(50, 100, 1, 0);
        houses.push_back({.number = "49", .position = at(495), .estimated = true});
        const auto east_row = east.street(right, {}, {"Border Ln", "Lon y Ffin"}, at(750), houses);
        /* another one with the name, further away and without a common house */
        east.street(right, {}, {"Border Lane"}, at(4'000), row_of_houses(1, 100, 1, 4'000));
        std::array maps = {west.map(), east.map()};
        for (int i = 0; i < 2; i++) {
            for (const FoundPlace &street : {west.found(west_row), east.found(east_row)}) {
                const StreetHouses found = find(street, maps);
                QVERIFY(found.is_known && found.is_complete);
                QCOMPARE(found.houses.size(), 100u);
                for (int number = 1; number <= 100; number++) {
                    const House &house = found.houses[static_cast<std::size_t>(number - 1)];
                    QCOMPARE(house.key, QString::number(number));
                    QVERIFY(!house.estimated);
                    /* the map that has it in its area knows the town */
                    const FoundPlace place = found.placeOf(house);
                    if (number != 50) QCOMPARE(place.address.town, number < 50 ? "Leftbridge" : "Rightford");
                }
            }
            std::swap(maps[0], maps[1]);
        }
        /* one of them is gone, but the user still looks at its street */
        StreetHouses found = find(west.found(west_row), {&maps[1], 1});
        QCOMPARE(maps[1].name, "Eastland");
        QVERIFY(!found.is_known && !found.is_complete);
        QCOMPARE(found.houses.size(), 0u);
        /* a new version of the map, with other ids */
        Region next;
        next.map_id = 3;
        next.town("Somewhere", at(0));
        next.street(next.town("Leftbridge", at(-1'000)), {}, {"Border Lane"}, at(310), row_of_houses(1, 5, 1, 0));
        const SearchedMap map = next.map();
        found = find(west.found(west_row), {&map, 1});
        QVERIFY(found.is_known);
        QCOMPARE(numbers(found), (QStringList{"1", "2", "3", "4", "5"}));
        QCOMPARE(found.streets.at(0).ref, (PlaceRef{MapId{3}, 3}));
    }

    /** As if somebody had typed it */
    void placeOfAHouse() {
        Region region;
        const qint64 town = region.town("Westport");
        const auto row = region.street(
            town, "Castle", {"High Street", "Stryd Fawr"}, at(0),
            {{.number = "12a", .position = at(30), .postcode = "WP1 1AA"},
             {.number = "14", .position = at(50), .estimated = true}});
        FoundPlace street = region.found(row);
        /* the user has typed the other name, and a number that isn't there */
        street.name = "Stryd Fawr";
        street.missing_number = "13";
        const SearchedMap map = region.map();
        const StreetHouses found = find(street, {&map, 1});
        FoundPlace place = found.placeOf(found.houses.at(0));
        QCOMPARE(place.kind, FoundPlace::Kind::House);
        QCOMPARE(place.name, "Stryd Fawr");
        QCOMPARE(place.other_name, "High Street");
        QCOMPARE(place.address.street, "Stryd Fawr");
        QCOMPARE(place.address.house_number, "12a");
        QCOMPARE(place.address.postal, "WP1 1AA");
        QCOMPARE(place.address.district, "Castle");
        QCOMPARE(place.address.town, "Westport");
        QCOMPARE(place.position, at(30));
        QCOMPARE(place.missing_number, QString());
        QVERIFY(!place.approximate && !place.has_numbers && !place.distance);
        place = found.placeOf(found.houses.at(1));
        QVERIFY(place.approximate);
    }

    void streetWithoutHouses() {
        Region region;
        const auto row = region.street(region.town("Westport"), {}, {"High Street"}, at(0), {});
        const StreetHouses found = find(region, row);
        QVERIFY(found.is_known && found.is_complete);
        QVERIFY(found.houses.empty());
    }

    /** Never say that a number isn't there if nobody could look */
    void brokenMaps() {
        Region region, other;
        other.map_id = 2;
        other.name = "Brokenland";
        const auto row = region.street(region.town("Westport"), {}, {"High Street"}, at(0), row_of_houses(1, 9, 1, 0));
        other.index.is_broken = true;
        std::array maps = {region.map(), other.map()};
        StreetHouses found = find(region.found(row), maps);
        QCOMPARE(found.houses.size(), 9u);
        QVERIFY(!found.is_complete);
        QCOMPARE(found.failed, QStringList{"Brokenland"});
        /* that one can't even be opened */
        const SearchedMap map = region.map();
        StreetHousesRequest request{.street = region.found(row), .failed_regions = {"Nowhere"}};
        found = find_street_houses(request, {&map, 1}, m_words, {});
        QCOMPARE(found.houses.size(), 9u);
        QVERIFY(found.is_known && !found.is_complete);
        QCOMPARE(found.failed, QStringList{"Nowhere"});
        /* one that is far away has nothing to do with the street */
        other.setArea(40'000, 90'000);
        maps[1] = other.map();
        found = find(region.found(row), maps);
        QVERIFY(found.is_complete);
        QCOMPARE(found.failed, QStringList());
        /* the map of the street itself */
        region.index.is_broken = true;
        maps[0] = region.map();
        found = find(region.found(row), maps);
        QVERIFY(!found.is_known && !found.is_complete);
        QCOMPARE(found.failed, QStringList{"Sampleland"});
        /* it breaks between the two questions */
        region.index.is_broken = false;
        int questions = 0;
        region.index.asked = [&] { region.index.is_broken = ++questions == 3; };
        found = find(region, row);
        QVERIFY(found.houses.empty());
        QVERIFY(!found.is_complete);
        QCOMPARE(found.failed, QStringList{"Sampleland"});
    }

    void stops() {
        Region region;
        const auto row = region.street(region.town("Westport"), {}, {"High Street"}, at(0), row_of_houses(1, 9, 1, 0));
        std::atomic<bool> canceled = false;
        int questions = 0;
        region.index.asked = [&] { questions++; };
        QCOMPARE(find(region, row, SearchStop(&canceled)).houses.size(), 9u);
        const int all = questions;
        for (int last = 1; last <= all; last++) {
            questions = 0;
            canceled = false;
            region.index.asked = [&] { canceled = ++questions == last; };
            QCOMPARE(find(region, row, SearchStop(&canceled)), StreetHouses());
            QCOMPARE(questions, last);
        }
        /* no time */
        region.index.asked = [] {};
        const StreetHouses found = find(region, row, SearchStop(nullptr, SearchStop::Clock::now()));
        QVERIFY(!found.is_complete);
    }

    /** Somebody can make a map on purpose that takes as long as possible: all houses have the same number */
    void sameNumbers_data() {
        QTest::addColumn<int>("distance"); /* between the parts of the street, in meters */
        QTest::newRow("same place") << 1;
        /* each house is compared with the ones of the other parts to find out whether it is the same street */
        QTest::newRow("other end of the town") << 1'500;
    }
    void sameNumbers() {
        QFETCH(int, distance);
        const auto measure = [&](int count) {
            Region region;
            const qint64 town = region.town("Westport");
            PlaceIndex::Row row;
            for (int part = 0; part < 3; part++) {
                /* some are in all parts, so that they are one street */
                std::vector<PlaceIndex::House> houses;
                for (int i = 0; i < count; i++) {
                    const GeoCoord position = i % 10 == 0 ? at(0, 100) : at(part * distance + i * 60, part * 20);
                    houses.push_back({.number = "1", .position = position});
                }
                row = region.street(town, {}, {"High Street"}, at(part * distance), std::move(houses));
            }
            const auto begin = SearchStop::Clock::now();
            const StreetHouses found = find(region, row);
            const std::chrono::duration<double, std::milli> time = SearchStop::Clock::now() - begin;
            return std::pair(found.streets.size(), time.count());
        };
        /* It must not look at each house for each other one, then eight times the houses would take 64 times as long,
         * and not about 10 times. How long they take depends on the build: with ASan and without optimization it is 40
         * times as long. The other programs can only make a measurement longer, so the shortest one counts. */
        constexpr int count = 2'000;
        constexpr double limit = 25;
        double few = std::numeric_limits<double>::max(), many = few;
        for (int i = 0; i < 3; i++) {
            const auto [streets, time] = measure(count);
            QCOMPARE(streets, 3u);
            few = std::min(few, time);
        }
        for (int i = 0; i < 3 && many >= limit * few; i++) {
            const auto [streets, time] = measure(8 * count);
            QCOMPARE(streets, 3u);
            many = std::min(many, time);
        }
        qInfo("%.1f ms, eight times the houses: %.1f ms", few, many);
        QCOMPARE_LT(many, limit * few);
    }

    void strangeTexts() {
        Region region;
        const qint64 town = region.town("Westport");
        std::vector<PlaceIndex::House> houses = row_of_houses(1, 9, 1, 0);
        houses.push_back({.number = QString(100'000, '1'), .position = at(0)});
        houses.push_back({.number = "<b>2</b>\n\u202e", .position = at(0)});
        PlaceIndex::Row row;
        for (int i = 0; i < 3; i++) row = region.street(town, {}, {"High Street"}, at(i), houses);
        const StreetHouses found = find(region, row);
        QCOMPARE(found.streets.size(), 3u);
        QVERIFY(found.houses.size() > 9);
        for (const House &house : found.houses) {
            QVERIFY(house.number.size() < 1'000);
            QVERIFY(!house.number.contains('\n') && !house.number.contains(QChar(0x202e)));
        }
    }

    /** The longest street of a big city */
    void isFast() {
        Region region;
        const qint64 town = region.town("Westport");
        PlaceIndex::Row row;
        for (int i = 0; i < 6; i++)
            row = region.street(
                town, QString::number(i), {"Newport Road"}, at(i * 900),
                row_of_houses(i * 1'000, i * 1'000 + 999, 1, 0));
        QBENCHMARK { QCOMPARE(find(region, row).houses.size(), 6'000u); }
        const std::vector<House> houses = find(region, row).houses;
        QBENCHMARK {
            const HouseFilter filter("7000");
            QCOMPARE(std::ranges::count_if(houses, [&](const House &house) { return filter.matches(house); }), 0);
            QVERIFY(!filter.closest(houses));
        }
    }
};

QTEST_GUILESS_MAIN(TestStreetHouses)
#include "testStreetHouses.moc"
