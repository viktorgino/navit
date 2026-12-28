/**
 * @file
 * @brief Searching in the index of a map package, with files that are made by the tests
 *
 * `randomDamage` always reads the same damaged files, NAVIT_TEST_FUZZ_SECONDS and NAVIT_TEST_FUZZ_SEED are the ones of
 * testPmtiles.cpp.
 */

#include <QElapsedTimer>
#include <QLoggingCategory>
#include <QRandomGenerator>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <array>
#include <atomic>
#include <functional>
#include <mutex>
#include <thread>

#include "core/map_search.h"
#include "core/search_service.h"
#include "core/text_normaliser.h"
#include "core/text_search.h"
#include "core/vocabulary.h"
#include "map/package/package_index.h"
#include "map_fixture.h"
#include "package_folder.h"
#include "search_file.h"
#include "slow_disk.h"

using namespace std::chrono_literals;

namespace {

using Type = PlaceIndex::Type;
using Row = PlaceIndex::Row;

/** Longer than a computer that is busy, or a virtual machine that stands still for a while */
constexpr auto no_limit = 1h;

/* the ids of rows, from the numbers in the tables */
constexpr qint64 place(qint64 number) { return 4 * number; }
constexpr qint64 street(qint64 number) { return 4 * number + 1; }
constexpr qint64 poi(qint64 number) { return 4 * number + 2; }

std::mutex log_mutex;
QStringList log_messages; /**< About the maps, the others are only in the second list */
QStringList all_messages;

void log(QtMsgType, const QMessageLogContext &context, const QString &message) {
    const std::lock_guard lock(log_mutex);
    const QByteArrayView category(context.category);
    if (category == "default") fprintf(stderr, "%s\n", qPrintable(message));
    if (category == "navit.map") log_messages += message;
    all_messages += message;
}

QStringList takeLog() {
    const std::lock_guard lock(log_mutex);
    return std::exchange(log_messages, {});
}

struct Position {
    double lat, lng;

    static qint64 cell(double value, double offset, double size) {
        return static_cast<qint64>(std::floor((value + offset) / size));
    }
    QByteArray sql() const {
        return QByteArray::number(qRound64(lat * 1e6)) + ',' + QByteArray::number(qRound64(lng * 1e6));
    }
    /** For the tables `place` and `poi` */
    QByteArray sqlWithCell() const {
        return sql() + ',' + QByteArray::number(cell(lat, 90, 0.0625) * 5760 + cell(lng, 180, 0.0625));
    }
    /** For the table `house_cell` */
    QByteArray houseCell() const { return QByteArray::number(cell(lat, 90, 0.005) * 72000 + cell(lng, 180, 0.005)); }
    QString word() const { return QChar(0xE000) + QString::number(cell(lat, 90, 0.25) * 1440 + cell(lng, 180, 0.25)); }
};

/** What the words of a row are made of. Nothing but the ones of the places is checked by the index. */
QByteArray words(qint64 id, const char *names, const Position &position, const QList<int> &towns = {}) {
    QStringList all = normalised_words(QString::fromUtf8(names));
    for (const int town : towns) all << QChar(0xE001) + QString::number(town);
    all << position.word();
    return "insert into words(rowid,text) values(" + QByteArray::number(id) + ",'" + all.join(' ').toUtf8() + "');";
}

constexpr Position newport{50.5, 8.5}, castle{50.51, 8.51}, other_newport{52.5, 10.5}, north{78.2, 15.6},
    west_of_the_date_line{10, 179.99}, east_of_the_date_line{10, -179.99};

/** All places are invented. There are two towns with the name Newport. */
QByteArray content() {
    const Position high_street{50.511, 8.511}, other_street{52.501, 10.501}, station_road{50.502, 8.502};
    const QByteArray numbers = HouseListWriter(50'511'000, 8'511'000)
                                   .add("1", 50'511'100, 8'511'200, 1)
                                   .add("3a", 50'511'200, 8'511'300, 2)
                                   .add("5", 50'511'300, 8'511'400, 0, true)
                                   .data,
                     other_numbers = HouseListWriter(52'501'000, 10'501'000).add("7", 52'501'100, 10'501'100).data;
    QByteArray ret =
        "insert into meta values('region','xx-one'),('build','2026110101'),('normaliser','1'),('detail.3','phone'),"
        "('detail.7','brand'),('detail.9','access'),('detail.12','operator');"
        "insert into kind values(1,'town_label_1e5','place=city'),(2,'town_label_2e3','place=suburb'),"
        "(3,'town_label_1e3','place=village'),(4,'poi_fuel','amenity=fuel'),(5,'','amenity=dentist'),"
        "(6,'poi_car_parking','amenity=parking'),(7,'no_such_type','shop=odd');"
        "insert into area values(1,'Testland',2,null,'XX'),(2,'Lowlands',4,1,null),(3,'Westshire',6,2,null),"
        "(4,'Newport Without',10,3,null);"
        "insert into name values(15,'de','Westmark');"
        "insert into place values(1,'Newport',1,null,4,120000,null," +
        newport.sqlWithCell() + ",4),(2,'Castle',2,1,4,null,null," + castle.sqlWithCell() +
        ",9),(3,'Newport',3,null,2,900,'NP7 7AA'," + other_newport.sqlWithCell() +
        ",13),(4,'Nordhavn',3,null,null,"
        "null,null," +
        north.sqlWithCell() + ",17),(5,'Westend',3,null,null,null,null," + west_of_the_date_line.sqlWithCell() +
        ",21),(6,'Eastend',3,null,null,null,null," + east_of_the_date_line.sqlWithCell() +
        ",25);"
        "insert into name values(4,'de','Neuhafen'),(4,'old_name','Porth'),(8,'de','Burg');"
        "insert into street values(1,'High Street',2,'NP1 1AA'," +
        high_street.sql() + "),(2,'High Street',3,null," + other_street.sql() + "),(3,'Station Road',1,null," +
        station_road.sql() +
        "),(4,'Lonely Lane',null,null,1000000,1000000);"
        "insert into name values(5,'de','Hauptstraße'),(5,'ref','A4;B40');"
        "insert into house values(1,'NP1 1AA|NP1 1AB',x'" +
        numbers.toHex() + "'),(2,null,x'" + other_numbers.toHex() + "');insert into house_cell values(" +
        high_street.houseCell() + ",1),(" + other_street.houseCell() +
        ",2);"
        "insert into postcode values('NP11AA','NP1 1AA',2,50511100,8511200),"
        "('NP11AB','NP1 1AB',2,50511300,8511200),('NP11AC','NP1 1AC',1,50511200,8511200),"
        "('NP101AA','NP10 1AA',1,50000000,8000000),('77777',null,3,52500000,10500000);"
        "insert into poi values(1,null,4,1,'12',2,50512000,8512000," +
        castle.sqlWithCell().split(',').last() + ",41),(2,'Newport Garage',4,3,null,1," + station_road.sqlWithCell() +
        ",45),(3,'Dr. Zahn',5,null,null,3," + other_newport.sqlWithCell() + ",49),(4,'Staff only',6,null,null,1," +
        newport.sqlWithCell() + ",53),(5,'City Car Park',6,null,null,1," + newport.sqlWithCell() +
        ",57),(6,'Oddity',7,null,null,1," + newport.sqlWithCell() + ",61),(7,'Date Fuel',4,null,null,6," +
        east_of_the_date_line.sqlWithCell() +
        ",65);"
        "insert into detail values(1,3,'+99 1'),(1,7,'Shell'),(1,12,'Oil Ltd'),(2,3,'+99 2'),(4,9,'private'),"
        "(5,9,'yes'),(5,3,'<b>1</b>');";
    ret += words(place(1), "Newport Neuhafen Porth Lowlands Westshire Westmark", newport);
    ret += words(place(2), "Castle Burg Newport Neuhafen Lowlands Westshire Westmark", castle);
    ret += words(place(3), "Newport Lowlands", other_newport) + words(place(4), "Nordhavn", north);
    ret += words(place(5), "Westend", west_of_the_date_line) + words(place(6), "Eastend", east_of_the_date_line);
    ret += words(street(1), "High Street Hauptstraße A4 B40 Castle Burg Newport Neuhafen", high_street, {1, 2});
    ret += words(street(2), "High Street Newport", other_street, {3});
    ret += words(street(3), "Station Road Newport Neuhafen", station_road, {1});
    ret += words(street(4), "Lonely Lane", {1, 1});
    ret += words(poi(2), "Newport Garage Neuhafen", station_road) + words(poi(3), "Dr. Zahn Newport", other_newport);
    ret += words(poi(4), "Staff only Newport", newport) + words(poi(5), "City Car Park Newport", newport);
    ret += words(poi(6), "Oddity Newport", newport) + words(poi(7), "Date Fuel Eastend", east_of_the_date_line);
    return ret;
}

QList<qint64> ids(const PlaceIndex::Rows &result) {
    QList<qint64> ret;
    for (const Row &row : result.rows) ret += row.id;
    return ret;
}

/** @param text Like "high str*", each word has to be there. With `|` between several alternatives. */
PlaceIndex::Query query(const QString &text) {
    PlaceIndex::Query ret;
    for (const QString &entry : text.split(' ', Qt::SkipEmptyParts)) {
        std::vector<PlaceIndex::Word> &words = ret.words.emplace_back();
        for (QString word : entry.split('|')) {
            const bool open = word.endsWith('*');
            if (open) word.chop(1);
            words.push_back({word.replace('+', ' '), open});
        }
    }
    return ret;
}

/** Everything that a search can ask for, to compare it */
struct Answers {
    std::vector<PlaceIndex::Rows> rows;
    std::vector<PlaceIndex::House> houses;
    std::vector<PlaceIndex::Detail> details;
    QString postcode;
    QStringList words;
    bool complete = true;
    bool has_fuel = false;

    bool operator==(const Answers &other) const {
        return std::ranges::equal(rows, other.rows, [](const auto &a, const auto &b) { return a.rows == b.rows; }) &&
               houses == other.houses && details == other.details && postcode == other.postcode &&
               words == other.words && complete == other.complete && has_fuel == other.has_fuel;
    }
};
/** @param text Is a part of every question that can have one */
Answers askAll(const PlaceIndex &index, const SearchStop &stop, const QString &text = "newport") {
    Answers ret;
    const auto add = [&](PlaceIndex::Rows rows) {
        ret.complete = ret.complete && rows.complete;
        ret.rows.push_back(std::move(rows));
    };
    add(index.find(query(text), stop));
    add(index.find(query("high s* " + text), stop));
    PlaceIndex::Query around = query(text);
    around.around = GeoCoord{newport.lat, newport.lng};
    add(index.find(around, stop));
    add(index.nearest({.center = *around.around, .distance = 30'000, .tags = {"amenity=fuel", text}}, stop));
    add(index.nearest({.center = *around.around, .distance = 500'000, .type = Type::Place}, stop));
    add(index.streetsAround({50.511, 8.511}, 50, stop));
    std::vector<qint64> found;
    for (const PlaceIndex::Rows &rows : ret.rows) {
        for (const Row &row : rows.rows) found.push_back(row.id);
    }
    for (const std::vector<std::vector<PlaceIndex::Word>> &words : {query("").words, query(text).words}) {
        PlaceIndex::Spots spots = index.along(
            {.areas = {{{50.4, 8.4}, {50.6, 8.6}}, {{52.4, 10.4}, {52.6, 10.6}}},
             .tags = {"amenity=fuel", text},
             .words = words},
            stop);
        std::ranges::sort(spots.spots, {}, &PlaceIndex::Spot::id);
        PlaceIndex::Rows rows{.rows = {}, .complete = spots.complete};
        for (const PlaceIndex::Spot &spot : spots.spots) {
            Row &row = rows.rows.emplace_back();
            row.id = spot.id;
            row.position = spot.position;
        }
        add(std::move(rows));
    }
    add(index.rows(std::array{poi(5), place(1), street(1), poi(77)}, stop));
    ret.houses = index.houses(found, stop);
    ret.details = index.details(found, stop);
    if (const auto postcode = index.postcode("NP1", 6, stop)) ret.postcode = postcode->name + postcode->town;
    index.postcode(text, 6, stop);
    ret.complete = index.vocabulary([&](QStringView word, int) { ret.words += word.toString(); }, stop) && ret.complete;
    ret.has_fuel = index.has({"amenity=fuel", text});
    return ret;
}

}  // namespace

class TestPackageIndex : public QObject {
    Q_OBJECT

    QTemporaryDir m_folder;
    QString m_path; /**< Of a file without a mistake, it isn't changed */
    std::unique_ptr<PackageIndex> m_index;

    QString write(const QString &name, const QByteArray &change = {}) const {
        const QString ret = m_folder.filePath(name);
        QFile::remove(ret);
        SearchFile::run(ret, "begin;" + SearchFile::schema() + content() + change + "commit;");
        return ret;
    }
    QList<qint64> find(const QString &text) const { return ids(m_index->find(query(text), SearchStop())); }

   private slots:
    void initTestCase() {
        QLoggingCategory::setFilterRules("*.debug=true");
        qInstallMessageHandler(log);
        SlowDisk::install();
        QVERIFY(m_folder.isValid());
        m_path = write("good.sqlite");
        m_index = std::make_unique<PackageIndex>(m_path, no_limit);
    }
    void init() { takeLog(); }
    void cleanup() { QVERIFY(!m_index->failed()); }
    /** Otherwise Qt writes at the very end that it unloads the plugins, and loses the data of the main thread by it */
    void cleanupTestCase() { QLoggingCategory::setFilterRules(QString()); }

#pragma region Results

    void readsPlaces() {
        const PlaceIndex::Rows all = m_index->find(query("westmark"), SearchStop());
        QVERIFY(all.complete);
        QCOMPARE(ids(all), (QList<qint64>{place(1), place(2)}));
        const Row &city = all.rows[0], &district = all.rows[1];
        QCOMPARE(city.type, Type::Place);
        QVERIFY(city.item == ItemType::fromName("town_label_1e5") && city.item != type_none);
        QCOMPARE(city.tag, "place=city");
        QCOMPARE(city.names, (QStringList{"Newport", "Neuhafen", "Porth"}));
        QCOMPARE(city.town, "");
        QCOMPARE(city.town_id, 0);
        QCOMPARE(city.county, "Westshire");
        QCOMPARE(city.country, "XX");
        QCOMPARE(city.context, (QStringList{"Westshire", "Westmark", "Lowlands"}));
        QCOMPARE(city.position, (GeoCoord{50.5, 8.5}));
        QCOMPARE(city.osm, 4);

        QCOMPARE(district.names, (QStringList{"Castle", "Burg"}));
        QCOMPARE(district.town, "Newport");
        QCOMPARE(district.town_id, city.id);
        QCOMPARE(district.district, "");
        QCOMPARE(district.context, (QStringList{"Newport", "Neuhafen", "Porth", "Westshire", "Westmark", "Lowlands"}));

        const Row other = m_index->find(query("newport lowlands"), SearchStop()).rows.back();
        QCOMPARE(other.id, place(3));
        QCOMPARE(other.postcode, "NP7 7AA");
        QCOMPARE(other.county, "");
        QCOMPARE(other.country, "XX");
    }

    void readsStreets() {
        const auto rows = m_index->find(query("high|hauptstrasse street|lane"), SearchStop()).rows;
        QCOMPARE(rows.size(), 2u);
        const Row &row = rows[0];
        QCOMPARE(row.id, street(1));
        QCOMPARE(row.type, Type::Street);
        QCOMPARE(row.names, (QStringList{"High Street", "Hauptstraße", "A4", "B40"}));
        QCOMPARE(row.district, "Castle");
        QCOMPARE(row.town, "Newport");
        QCOMPARE(row.town_id, place(1));
        QCOMPARE(row.county, "Westshire");
        QCOMPARE(row.country, "XX");
        QCOMPARE(row.postcode, "NP1 1AA");
        QCOMPARE(
            row.context,
            (QStringList{"Castle", "Burg", "Newport", "Neuhafen", "Porth", "Westshire", "Westmark", "Lowlands"}));
        QVERIFY(row.has_numbers && row.tag.isEmpty() && row.item == type_none);
        QCOMPARE(row.osm, 0);
        /* another town with the same name */
        QCOMPARE(rows[1].town, "Newport");
        QCOMPARE(rows[1].district, "");
        QCOMPARE(rows[1].town_id, place(3));
        QVERIFY(!m_index->find(query("station"), SearchStop()).rows.at(0).has_numbers);
        /* everything but the position can be missing */
        const Row lonely = m_index->find(query("lonely"), SearchStop()).rows.at(0);
        QCOMPARE(lonely.town, "");
        QCOMPARE(lonely.context, QStringList());
    }

    /** As somebody has written them into OpenStreetMap */
    void separatesOtherNames() {
        const PackageIndex index(
            write(
                "names.sqlite",
                "insert into name values(5,'alt_name','Big Street; Old Street ;;'),(4,'loc_name','Port;Haven'),"
                "(15,'cy','Gorllewin;Marc');update street set name='High;Street' where id=1;"),
            no_limit);
        const Row row = index.find(query("hauptstrasse"), SearchStop()).rows.at(0);
        /* the one on the signs stays as it is */
        QStringList names = row.names;
        QCOMPARE(names.takeFirst(), "High;Street");
        names.sort();
        QCOMPARE(names, (QStringList{"A4", "B40", "Big Street", "Hauptstraße", "Old Street"}));
        for (const char *name : {"Port", "Haven", "Gorllewin", "Marc"}) QVERIFY2(row.context.contains(name), name);
        QVERIFY(row.context.filter(";").isEmpty());
    }

    void readsPointsOfInterest() {
        const auto fuel = m_index->nearest({.center = {50.5, 8.5}, .distance = 5000, .tags = {"amenity=fuel"}}, {});
        QCOMPARE(ids(fuel), (QList<qint64>{poi(2), poi(1)}));
        QVERIFY(fuel.complete);
        const Row &garage = fuel.rows[0], &shell = fuel.rows[1];
        QCOMPARE(shell.names, QStringList());
        QCOMPARE(shell.brand, "Shell");
        QCOMPARE(shell.operated_by, "Oil Ltd");
        QCOMPARE(shell.street, "High Street");
        QCOMPARE(shell.house_number, "12");
        QCOMPARE(shell.district, "Castle");
        QCOMPARE(shell.town, "Newport");
        QCOMPARE(shell.county, "Westshire");
        QVERIFY(shell.item == ItemType::fromName("poi_fuel"));
        QCOMPARE(shell.osm, 41);
        QCOMPARE(garage.names, QStringList{"Newport Garage"});
        QCOMPARE(garage.brand + garage.operated_by, "");
        QCOMPARE(garage.street, "Station Road");
        QCOMPARE(garage.house_number, "");
        QCOMPARE(garage.town, "Newport");
        QCOMPARE(garage.district, "");
        /* a type of a later version */
        const Row odd = m_index->find(query("oddity"), SearchStop()).rows.at(0);
        QVERIFY(odd.item == type_none);
        QCOMPARE(odd.tag, "shop=odd");
    }

    void findsWords() {
        QCOMPARE(find("lonely"), QList<qint64>{street(4)});
        QCOMPARE(find("lon"), QList<qint64>());
        QCOMPARE(find("lon*"), QList<qint64>{street(4)});
        QCOMPARE(find("newport high"), (QList<qint64>{street(1), street(2)}));
        QCOMPARE(find("burg|lowlands high"), QList<qint64>{street(1)});
        QCOMPARE(find("hautpstrasse|lonely"), QList<qint64>{street(4)});
        /* a word that was typed without its spaces: only the last part may go on */
        QCOMPARE(find("citycarpark|city+car+park"), QList<qint64>{poi(5)});
        QCOMPARE(find("city+car+pa"), QList<qint64>());
        QCOMPARE(find("city+car+pa*"), QList<qint64>{poi(5)});
        QCOMPARE(find("ci+car+park*"), QList<qint64>());
        QVERIFY(m_index->find({}, SearchStop()).rows.empty());
        PlaceIndex::Query empty_entry = query("newport");
        empty_entry.words.emplace_back();
        QVERIFY(m_index->find(empty_entry, SearchStop()).rows.empty());
        QCOMPARE(takeLog(), QStringList());
    }

    /** The full-text search has a language of its own, nothing of it may work and nothing may be an error */
    void strangeWords_data() {
        QTest::addColumn<QString>("word");
        for (const char *word :
             {"\"",
              "\"\"",
              "\"newport",
              "newport\"",
              "newport\" OR \"high",
              "*",
              "new*port",
              "^newport",
              "NEAR(newport high)",
              "NEAR(\"newport\")",
              "text:newport",
              "{text}:newport",
              "-newport",
              "newport)",
              "(newport",
              "new_port",
              "new-port",
              "new'port",
              "'",
              ";",
              "?1",
              " ",
              "\n"})
            QTest::newRow(word) << QString(word);
        QTest::newRow("zero") << QString(QChar(0));
        QTest::newRow("half of a character") << QString("newport") + QChar(0xD800);
        QTest::newRow("word of a cell") << newport.word();
        QTest::newRow("word of a town") << QChar(0xE001) + QString("1");
    }
    void strangeWords() {
        QFETCH(QString, word);
        for (const bool open : {false, true}) {
            PlaceIndex::Query alone;
            alone.words = {{{word, open}}};
            QCOMPARE(ids(m_index->find(alone, SearchStop())), QList<qint64>());
            alone.words = {{{"lonely"}, {word, open}}};
            QCOMPARE(ids(m_index->find(alone, SearchStop())), QList<qint64>{street(4)});
            alone.words = {{{"lonely"}}, {{word, open}}};
            QCOMPARE(ids(m_index->find(alone, SearchStop())), QList<qint64>());
        }
        QVERIFY(!m_index->has({word}));
        QCOMPARE(ids(m_index->nearest({.center = {50.5, 8.5}, .tags = {word}}, SearchStop())), QList<qint64>());
        QVERIFY(!m_index->postcode(word, 6, SearchStop()));
        QCOMPARE(takeLog(), QStringList());
    }

    void operatorsAreWords() {
        const QString path = write(
            "operators.sqlite",
            words(street(5), "and or not near", {1, 1}) + "insert into street values(5,'And Or',null,null,0,0);");
        const PackageIndex index(path, no_limit);
        for (const char *text : {"and", "AND", "or", "OR not", "NEAR", "nea*"})
            QCOMPARE(ids(index.find(query(text), SearchStop())), QList<qint64>{street(5)});
        QVERIFY(!index.failed());
    }

    void manyWords() {
        QCOMPARE(find(QString("newport ").repeated(64)).size(), 11);
        QElapsedTimer timer;
        timer.start();
        QCOMPARE(find(QString("n* ").repeated(100'000)), QList<qint64>());
        QCOMPARE(find(QString("n*|").repeated(100'000)), QList<qint64>());
        QCOMPARE(find(QString("newport+").repeated(100'000)), QList<qint64>());
        QCOMPARE(find(QString(1'000'000, 'n')), QList<qint64>());
        QVERIFY(timer.elapsed() < 20'000);
        QCOMPARE(takeLog(), QStringList());
    }

    /** The important ones of each type first, although the types are in different tables */
    void limits() {
        const PlaceIndex::Rows all = m_index->find(query("newport"), SearchStop());
        QVERIFY(all.complete);
        const QList<qint64> expected{place(1), street(1), place(2), street(2), poi(2),
                                     place(3), street(3), poi(3),   poi(4),    poi(5)};
        QCOMPARE(ids(all), expected + QList<qint64>{poi(6)});
        for (int limit = 1; limit < 11; limit++) {
            PlaceIndex::Query some = query("newport");
            some.limit = limit;
            const PlaceIndex::Rows rows = m_index->find(some, SearchStop());
            QCOMPARE(ids(rows), expected.first(std::min(limit, 10)));
            QVERIFY(!rows.complete);
        }
        PlaceIndex::Query typed = query("newport");
        typed.limit = 3;
        typed.type = Type::Place;
        QCOMPARE(ids(m_index->find(typed, SearchStop())), (QList<qint64>{place(1), place(2), place(3)}));
        QVERIFY(m_index->find(typed, SearchStop()).complete);
        typed.type = Type::Poi;
        QCOMPARE(ids(m_index->find(typed, SearchStop())), (QList<qint64>{poi(2), poi(3), poi(4)}));
        typed.limit = 0;
        QCOMPARE(ids(m_index->find(typed, SearchStop())), QList<qint64>());

        const QString path = write(
            "many.sqlite",
            "with recursive n(i) as (select 10 union all select i+1 from n where i<2000) insert into poi "
            "select i,'Shop '||i,4,1,null,1,50500000,8500000+i,14548360,4*i from n;"
            "with recursive n(i) as (select 10 union all select i+1 from n where i<2000) insert into words(rowid,text) "
            "select 4*i+2,'shop' from n;");
        const PackageIndex many(path, no_limit);
        PlaceIndex::Query shops = query("shop");
        shops.limit = 100'000;
        const PlaceIndex::Rows rows = many.find(shops, SearchStop());
        QCOMPARE(rows.rows.size(), std::size_t(PackageIndex::max_found));
        QVERIFY(!rows.complete);
        QCOMPARE(rows.rows.back().names, QStringList{"Shop 1009"});
        QCOMPARE(rows.rows.back().town, "Newport");
        QVERIFY(!many.failed());
    }

    void streetsOfATown() {
        const auto streets = [&](const char *text, qint64 town) {
            PlaceIndex::Query streets = query(text);
            streets.town = town;
            return ids(m_index->find(streets, SearchStop()));
        };
        QCOMPARE(streets("h*", place(1)), QList<qint64>{street(1)});
        QCOMPARE(streets("h*", place(2)), QList<qint64>{street(1)});
        QCOMPARE(streets("h*", place(3)), QList<qint64>{street(2)});
        QCOMPARE(streets("newport", place(1)), (QList<qint64>{street(1), street(3)}));
        for (const qint64 no_town : {street(1), poi(1), place(99), qint64(0), qint64(-4)})
            QCOMPARE(streets("h*", no_town), QList<qint64>());
    }

    void findsAround() {
        const auto around = [&](const char *text, double lat, double lng) {
            PlaceIndex::Query query = ::query(text);
            query.around = GeoCoord{lat, lng};
            return ids(m_index->find(query, SearchStop()));
        };
        QCOMPARE(around("newport high", 50.4, 8.6), QList<qint64>{street(1)});
        QCOMPARE(around("newport high", 52.6, 10.4), QList<qint64>{street(2)});
        QCOMPARE(around("newport high", 51.5, 9.5), QList<qint64>());
        /* about 10 km, where a cell is only 5 km wide */
        QCOMPARE(around("nordhavn", 78.2, 15.6 + 0.43), QList<qint64>{place(4)});
        QCOMPARE(around("nordhavn", 78.2, 15.6 - 0.43), QList<qint64>{place(4)});
        /* on the other side of the date line */
        QCOMPARE(around("westend", 10, -179.95), QList<qint64>{place(5)});
        QCOMPARE(around("eastend", 10, 179.95), (QList<qint64>{place(6), poi(7)}));
        QCOMPARE(around("eastend", 10, 180), (QList<qint64>{place(6), poi(7)}));
        for (const GeoCoord &strange :
             {GeoCoord{90, 0}, GeoCoord{-90, 180}, GeoCoord{91, 0}, GeoCoord{NAN, 0}, GeoCoord{0, INFINITY}})
            QCOMPARE(around("newport", strange.lat, strange.lng), QList<qint64>());
    }

#pragma endregion
#pragma region Around a position

    void nearest() {
        const auto nearest = [&](PlaceIndex::Nearest query) { return ids(m_index->nearest(query, SearchStop())); };
        const GeoCoord center{newport.lat, newport.lng};
        QCOMPARE(nearest({.center = center, .distance = 200}), (QList<qint64>{poi(5), poi(6)}));
        /* the private car park is never there */
        QCOMPARE(
            nearest({.center = center, .distance = 1'000'000, .tags = {"amenity=parking"}}), QList<qint64>{poi(5)});
        /* but it can be asked for */
        QCOMPARE(
            nearest({.center = center, .distance = 1'000'000, .tags = {"amenity=parking"}, .restricted = true}).size(),
            2);
        for (const char *access : {"no", "disabled", "coach"}) {
            const QString path =
                write("access.sqlite", "update detail set value='" + QByteArray(access) + "' where poi=5 and key=9;");
            const PackageIndex index(path);
            QCOMPARE(
                ids(index.nearest({.center = center, .distance = 1000, .tags = {"amenity=parking"}}, SearchStop())),
                QList<qint64>());
            const PlaceIndex::Nearest all{
                .center = center, .distance = 1000, .tags = {"amenity=parking"}, .restricted = true};
            QVERIFY(ids(index.nearest(all, SearchStop())).contains(poi(5)));
        }
        const QStringList both{"amenity=dentist", "amenity=fuel"};
        QCOMPARE(
            nearest({.center = center, .distance = 500'000, .tags = both}), (QList<qint64>{poi(2), poi(1), poi(3)}));
        const PlaceIndex::Rows first =
            m_index->nearest({.center = center, .distance = 500'000, .tags = both, .limit = 1}, SearchStop());
        QCOMPARE(ids(first), QList<qint64>{poi(2)});
        QVERIFY(!first.complete);
        QCOMPARE(nearest({.center = center, .distance = 500'000, .tags = {"amenity=nothing"}}), QList<qint64>());
        /* 263 m */
        QCOMPARE(nearest({.center = center, .distance = 260, .tags = {"amenity=fuel"}}), QList<qint64>());
        QCOMPARE(nearest({.center = center, .distance = 266, .tags = {"amenity=fuel"}}), QList<qint64>{poi(2)});

        QCOMPARE(
            nearest({.center = {50.509, 8.509}, .distance = 5000, .type = Type::Place}),
            (QList<qint64>{place(2), place(1)}));
        QCOMPARE(
            nearest({.center = {50.509, 8.509}, .distance = 5000, .type = Type::Place, .tags = {"place=city"}}),
            QList<qint64>{place(1)});
        /* over the date line, from both sides. 2.2 km. */
        QCOMPARE(nearest({.center = {10, 179.99}, .distance = 3000}), QList<qint64>{poi(7)});
        QCOMPARE(nearest({.center = {10, 179.99}, .distance = 2000}), QList<qint64>());
        QCOMPARE(
            nearest({.center = {10, -179.98}, .distance = 5000, .type = Type::Place}),
            (QList<qint64>{place(6), place(5)}));
        QCOMPARE(nearest({.center = {78.2, 15.6}, .distance = 1, .type = Type::Place}), QList<qint64>{place(4)});
        /* close to it, and so far away that it looks for the kinds in another way */
        for (const double distance : {50'000., 90'000., 1'000'000.})
            QCOMPARE(
                nearest({.center = {50.6, 8.6}, .distance = distance, .tags = {"amenity=fuel"}}),
                (QList<qint64>{poi(1), poi(2)}));
        for (const double lng : {179.99, -179.99})
            QCOMPARE(
                nearest({.center = {10, lng}, .distance = 5000, .tags = {"amenity=dentist", "amenity=fuel"}}),
                QList<qint64>{poi(7)});
        /* the whole earth, with a pole in it */
        for (const double distance : {1e9, double(INFINITY)})
            QCOMPARE(nearest({.center = {89, 100}, .distance = distance, .type = Type::Place}).size(), 6);

        QCOMPARE(nearest({.center = center, .distance = 5000, .type = Type::Street}), QList<qint64>());
        QCOMPARE(nearest({.center = center, .distance = -1}), QList<qint64>());
        QCOMPARE(nearest({.center = center, .distance = NAN}), QList<qint64>());
        QCOMPARE(nearest({.center = {NAN, NAN}}), QList<qint64>());
        QCOMPARE(nearest({.center = center, .limit = 0}), QList<qint64>());
        QCOMPARE(takeLog(), QStringList());
    }

    /** What the search along a route looks for: only what is in the areas and in the ones of the grid that they touch
     */
    void along() {
        using Areas = std::vector<std::pair<GeoCoord, GeoCoord>>;
        const auto along = [&](PlaceIndex::Along query) {
            const PlaceIndex::Spots spots = m_index->along(query, SearchStop());
            QList<qint64> ret;
            for (const PlaceIndex::Spot &spot : spots.spots) ret += spot.id;
            std::ranges::sort(ret);
            return spots.complete ? ret : QList<qint64>{-1};
        };
        const Areas around_newport{{{50.49, 8.49}, {50.505, 8.505}}, {{50.5, 8.5}, {50.515, 8.515}}};
        QCOMPARE(along({.areas = around_newport, .tags = {"amenity=fuel"}}), (QList<qint64>{poi(1), poi(2)}));
        /* without the private one */
        QCOMPARE(along({.areas = around_newport, .tags = {"amenity=parking"}}), QList<qint64>{poi(5)});
        QCOMPARE(
            along({.areas = around_newport, .tags = {"amenity=parking", "amenity=fuel", "amenity=dentist"}}),
            (QList<qint64>{poi(1), poi(2), poi(5)}));
        /* a long way with the other town at its end, and nothing between them */
        Areas way;
        for (int i = 0; i <= 200; i++)
            way.push_back({{50.5 + 0.01 * i, 8.5 + 0.01 * i}, {50.51 + 0.01 * i, 8.51 + 0.01 * i}});
        QCOMPARE(
            along({.areas = way, .tags = {"amenity=dentist", "amenity=fuel"}}),
            (QList<qint64>{poi(1), poi(2), poi(3)}));
        QCOMPARE(
            along({.areas = way, .words = query("newport").words}), (QList<qint64>{poi(2), poi(3), poi(5), poi(6)}));
        QCOMPARE(along({.areas = way, .words = query("gar*").words}), QList<qint64>{poi(2)});
        QCOMPARE(along({.areas = {way.back()}, .words = query("newport").words}), QList<qint64>{poi(3)});
        QCOMPARE(along({.areas = {{{40, 1}, {41, 2}}}, .tags = {"amenity=fuel"}}), QList<qint64>());

        const PlaceIndex::Spots named = m_index->along({.areas = way, .tags = {"amenity=fuel"}}, SearchStop());
        QCOMPARE(named.spots.size(), std::size_t(2));
        for (const PlaceIndex::Spot &spot : named.spots) {
            QCOMPARE(spot.has_name, spot.id == poi(2)); /* the other one only has a brand */
            const PlaceIndex::Rows row = m_index->rows(std::array{spot.id}, SearchStop());
            QCOMPARE(row.rows.size(), std::size_t(1));
            QCOMPARE(row.rows[0].position, spot.position);
        }

        QCOMPARE(along({.areas = way}), QList<qint64>());
        QCOMPARE(along({.tags = {"amenity=fuel"}}), QList<qint64>());
        QCOMPARE(
            along({.areas = {{{NAN, 0}, {50, 10}}, {{50, 8}, {INFINITY, 9}}}, .tags = {"amenity=fuel"}}),
            QList<qint64>());
        QCOMPARE(takeLog(), QStringList());
    }

    void rowsWithIds() {
        const auto rows = [&](const std::vector<qint64> &ids) {
            PlaceIndex::Rows ret = m_index->rows(ids, SearchStop());
            if (ret.complete) std::ranges::sort(ret.rows, {}, &Row::id);
            return ret.rows;
        };
        const std::vector<Row> three = rows({poi(2), place(1), street(1)});
        QCOMPARE(three.size(), std::size_t(3));
        QCOMPARE(three[0].id, place(1));
        QCOMPARE(three[2].names.value(0), "Newport Garage");
        /* the same as from the other questions */
        QVERIFY(std::ranges::count(m_index->find(query("garage"), SearchStop()).rows, three[2]) == 1);
        QVERIFY(rows({}).empty());
        QVERIFY(rows({poi(1000), -5, 3}).empty());
        /* more than there are in one question */
        std::vector<qint64> many;
        for (int i = 1; i <= 700; i++) many.push_back(poi(i));
        QCOMPARE(rows(many).size(), std::size_t(7));
        QCOMPARE(takeLog(), QStringList());
    }

    void streetsAround() {
        const auto streets = [&](double lat, double lng, double distance) {
            return ids(m_index->streetsAround({lat, lng}, distance, SearchStop()));
        };
        QCOMPARE(streets(50.511, 8.511, 15), QList<qint64>{street(1)});
        QCOMPARE(m_index->streetsAround({50.511, 8.511}, 15, SearchStop()).rows[0].town, "Newport");
        /* the next cell */
        QCOMPARE(streets(50.5149, 8.511, 15), QList<qint64>{street(1)});
        QCOMPARE(streets(50.5151, 8.511, 15), QList<qint64>{street(1)});
        QCOMPARE(streets(50.52, 8.511, 15), QList<qint64>());
        QCOMPARE(streets(51.5, 9.5, 300'000), (QList<qint64>{street(1), street(2)}));
        QCOMPARE(streets(51.5, 9.5, NAN), QList<qint64>());
        QCOMPARE(streets(100, 9.5, 15), QList<qint64>());
    }

#pragma endregion
#pragma region Parts of rows

    void houses() {
        /* streets without numbers and other rows are ignored, also if there are more than fit into a question */
        std::vector<qint64> streets{poi(1), place(1), street(2), street(3), -3, 0};
        for (qint64 i = 1000; i < 1300; i++) streets.push_back(street(i));
        streets.push_back(street(1));
        const auto houses = m_index->houses(streets, SearchStop());
        QCOMPARE(houses.size(), 4u);
        QCOMPARE(houses[0], (PlaceIndex::House{street(2), "7", {52.5011, 10.5011}, {}, false}));
        QCOMPARE(houses[1], (PlaceIndex::House{street(1), "1", {50.5111, 8.5112}, "NP1 1AA", false}));
        QCOMPARE(houses[2].number, "3a");
        QCOMPARE(houses[2].postcode, "NP1 1AB");
        QVERIFY(houses[3].estimated);
        QVERIFY(m_index->houses({}, SearchStop()).empty());
    }

    /** Whoever looks for a number has to get all of them, or an error */
    void manyHouses() {
        /* Each house is one number and some centimeters further, the first byte is the version. A statement with all of
         * them would be too long. */
        const QByteArray add =
            "insert into house select id,'NP1 1AA',cast(cast(x'01' as text)||"
            "replace(hex(zeroblob(20000)),'00',cast(x'04020201' as text)) as blob) from street where id>2;";
        const std::vector<qint64> all{street(3), street(4), street(5)}, some{street(3), street(4)};
        const QByteArray streets = "insert into street values(5,'Long Lane',null,null,0,0);";
        const PackageIndex index(write("houses.sqlite", streets + add), no_limit);
        QCOMPARE(index.houses(some, SearchStop()).size(), 40'000u);
        QVERIFY(!index.failed());
        QVERIFY(index.houses(all, SearchStop()).size() < 60'000u);
        QVERIFY(index.failed());
        QCOMPARE(takeLog().size(), 1);
    }

    void details() {
        const std::vector<qint64> pois{poi(5), street(1), poi(3), poi(99), poi(1)};
        const std::vector<PlaceIndex::Detail> expected{
            {poi(5), "phone", "<b>1</b>"},
            {poi(5), "access", "yes"},
            {poi(1), "phone", "+99 1"},
            {poi(1), "brand", "Shell"},
            {poi(1), "operator", "Oil Ltd"}};
        QCOMPARE(m_index->details(pois, SearchStop()), expected);
        /* a caller can have the same one from several searches, also so many that they need several questions */
        std::vector<qint64> often;
        for (int i = 0; i < 150; i++) often.insert(often.end(), pois.begin(), pois.end());
        QCOMPARE(m_index->details(often, SearchStop()), expected);
    }

    /** Only some packages have what the map compiler has made of the opening hours */
    void hours() {
        QVERIFY(!m_index->hasHours(SearchStop()));
        const PackageIndex index(write("hours.sqlite", "insert into meta values('detail.20','hours');"));
        QVERIFY(index.hasHours(SearchStop()));
    }

    void postcodes() {
        const SearchStop stop;
        const auto whole = m_index->postcode("NP11AB", 6, stop);
        QVERIFY(whole);
        QCOMPARE(whole->name, "NP1 1AB");
        QCOMPARE(whole->position, (GeoCoord{50.5113, 8.5112}));
        QCOMPARE(whole->district, "Castle");
        QCOMPARE(whole->town, "Newport");
        QCOMPARE(whole->county, "Westshire");
        /* the middle of the three, but not of the NP10 */
        const auto part = m_index->postcode("NP1", 6, stop);
        QCOMPARE(part->name, "NP1");
        QCOMPARE(part->position, (GeoCoord{50.5112, 8.5112}));
        QCOMPARE(part->town, "Newport");
        QCOMPARE(part->district, "");
        QCOMPARE(m_index->postcode("NP11", 6, stop)->name, "NP1 1");
        QCOMPARE(m_index->postcode("NP1", 7, stop)->position, (GeoCoord{50, 8}));
        QCOMPARE(m_index->postcode("77777", 5, stop)->name, "77777");
        QCOMPARE(m_index->postcode("777", 5, stop)->town, "Newport");
        for (const char *missing : {"NP11AX", "NP2", "", "%", "NP1 1AB", "np11ab"})
            QVERIFY2(!m_index->postcode(missing, 6, stop), missing);
        QVERIFY(!m_index->postcode("NP11AB", 5, stop));

        /* half of a country has no middle that helps anybody, but that is no error */
        const PackageIndex many(
            write(
                "postcodes.sqlite",
                "with recursive n(i) as (select 100000 union all select i+1 from n where i<250000) insert into "
                "postcode select 'X'||i,null,1,50000000,8000000 from n;"),
            no_limit);
        QVERIFY(!many.postcode("X", 7, stop));
        QVERIFY(many.postcode("X1", 7, stop) && !many.failed());
        QCOMPARE(takeLog(), QStringList());
    }

    void vocabulary() {
        QStringList words;
        QMap<QString, int> rows;
        QVERIFY(m_index->vocabulary(
            [&](QStringView word, int count) {
                words += word.toString();
                rows[words.last()] = count;
            },
            SearchStop()));
        QVERIFY(std::ranges::is_sorted(words));
        QCOMPARE(rows["newport"], 11);
        QCOMPARE(rows["hauptstrasse"], 1);
        for (const QString &word : words) QCOMPARE(normalised_words(word), QStringList{word});
    }

    /** More than anything else that is read. Without the list there would be no correction, and with a part of it all
     * words behind that would look like errors. */
    void hugeVocabulary() {
        const PackageIndex index(
            write(
                "words.sqlite",
                "with recursive n(i) as (select 0 union all select i+1 from n where i<299999) "
                "insert into words(rowid,text) select 4000002+4*(i/1000), group_concat(printf('%036d',i),' ') from n "
                "group by i/1000;"),
            no_limit);
        const auto words = Vocabulary::read(index, SearchStop());
        QVERIFY(words);
        QVERIFY(!index.failed());
        QVERIFY(words->memory() < 14'000'000);
        QCOMPARE(words->count(u"newport", 5).whole, 11);
        QCOMPARE(takeLog(), QStringList());
    }

    void has() {
        QVERIFY(m_index->has({"amenity=fuel"}));
        QVERIFY(m_index->has({"amenity=nothing", "amenity=dentist"}));
        for (const char *tag : {"amenity=nothing", "amenity", "fuel", "", "place=city", "%"})
            QVERIFY2(!m_index->has({tag}), tag);
        QVERIFY(!m_index->has({}));
    }

#pragma endregion
#pragma region Errors

    /** Navit starts with all packages, so that must not wait for the disk */
    void opensTheFileLater() {
        const QString path = m_folder.filePath("later.sqlite");
        const PackageIndex index(path, no_limit), missing(m_folder.filePath("missing.sqlite"), no_limit);
        QVERIFY(!index.failed() && !missing.failed());
        write("later.sqlite");
        QCOMPARE(ids(index.find(query("lonely"), SearchStop())), QList<qint64>{street(4)});
        QCOMPARE(takeLog(), QStringList());

        for (int i = 0; i < 3; i++) {
            const PlaceIndex::Rows rows = missing.find(query("lonely"), SearchStop());
            QVERIFY(rows.rows.empty() && !rows.complete && missing.failed());
        }
        const QStringList messages = takeLog();
        QCOMPARE(messages.size(), 1);
        QVERIFY2(messages[0].contains("missing.sqlite: the file is missing"), qPrintable(messages[0]));
    }

    void cannotBeUsed_data() {
        QTest::addColumn<QByteArray>("change");
        QTest::addColumn<QString>("message");
        const QString other_words = "its words are the ones of another version of Navit";
        QTest::newRow("newer words") << QByteArray("update meta set value='2' where key='normaliser';") << other_words;
        QTest::newRow("older words") << QByteArray("update meta set value='0' where key='normaliser';") << other_words;
        QTest::newRow("no version") << QByteArray("delete from meta;") << other_words;
        QTest::newRow("later format") << QByteArray("pragma user_version=2000;") << "this version of Navit is too old";
        QTest::newRow("unknown table") << QByteArray("create table evil(x);") << "the file is damaged";
    }
    void cannotBeUsed() {
        QFETCH(QByteArray, change);
        QFETCH(QString, message);
        const PackageIndex index(write("other.sqlite", change), no_limit);
        for (int i = 0; i < 2; i++) QVERIFY(askAll(index, SearchStop()) == askAll(index, SearchStop()));
        QVERIFY(index.failed());
        QVERIFY(index.find(query("newport"), SearchStop()).rows.empty());
        QStringList messages = takeLog();
        messages.removeIf([](const QString &line) { return line.startsWith("Can't use"); }); /* the detail */
        QCOMPARE(messages.size(), 1);
        QVERIFY2(messages[0].contains("other.sqlite: " + message), qPrintable(messages[0]));
    }

    /** Only a part can't be read, which is noticed after the index was used for a while */
    void damagedPage() {
        const QString path = write("page.sqlite");
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadWrite));
        const qsizetype page = file.readAll().indexOf("Newport Garage") / 4096 * 4096;
        QVERIFY(page > 0 && file.seek(page));
        file.write(QByteArray(4096, '\xff'));
        file.close();
        const PackageIndex index(path, no_limit);
        QCOMPARE(ids(index.find(query("lonely"), SearchStop())), QList<qint64>{street(4)});
        QVERIFY(!index.failed());
        QVERIFY(!index.find(query("garage"), SearchStop()).complete);
        QVERIFY(index.failed());
        QVERIFY(index.find(query("lonely"), SearchStop()).rows.empty());
        QVERIFY(!index.has({"amenity=fuel"}));
        const QStringList messages = takeLog();
        QCOMPARE(messages.size(), 1);
        QVERIFY2(messages[0].contains("page.sqlite") && messages[0].contains("malformed"), qPrintable(messages[0]));
    }

    /** SQLite can't notice this. Without an error the user would hear that the map doesn't have the house. */
    void damagedList() {
        const PackageIndex index(write("list.sqlite", "update house set list=x'0105' where street=2;"), no_limit);
        const std::vector<qint64> good{street(1)}, both{street(1), street(2)};
        QCOMPARE(index.houses(good, SearchStop()).size(), 3u);
        QVERIFY(!index.failed());
        index.houses(both, SearchStop());
        QVERIFY(index.failed());
        QVERIFY(index.houses(good, SearchStop()).empty());
        QCOMPARE(takeLog().size(), 1);
    }

    /** An SD card that is pulled out, or a file that is written over */
    void shorterFile() {
        const QString path = write(
            "shorter.sqlite",
            "with recursive n(i) as (select 100 union all select i+1 from n "
            "where i<5000) insert into detail select i,3,'+99 '||i from n;");
        const PackageIndex index(path, no_limit);
        QCOMPARE(ids(index.find(query("lonely"), SearchStop())), QList<qint64>{street(4)});
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadWrite) && file.resize(3 * 4096));
        file.close();
        askAll(index, SearchStop());
        QVERIFY(index.failed());
        QCOMPARE(takeLog().size(), 1);
    }

    /** Whoever cancels a search needs a new one a moment later, also if it was the one that opened the file */
    void canceled() {
        const std::atomic<bool> canceled = true;
        const PackageIndex index(m_path, no_limit);
        const Answers nothing = askAll(index, SearchStop(&canceled));
        QVERIFY(!nothing.complete && nothing.words.isEmpty() && nothing.houses.empty() && nothing.postcode.isEmpty());
        for (const PlaceIndex::Rows &rows : nothing.rows) QVERIFY(rows.rows.empty() && !rows.complete);
        QVERIFY(!index.failed());
        QVERIFY(askAll(index, SearchStop()) == askAll(*m_index, SearchStop()));
        QCOMPARE(takeLog(), QStringList());
    }

    /** Stops at all moments, from before the file is open until everything was found */
    void stopsAnywhere() {
        const Answers expected = askAll(*m_index, SearchStop());
        QVERIFY(expected.complete);
        const PackageIndex used(m_path, no_limit);
        int stopped = 0;
        std::chrono::microseconds time(0);
        for (bool complete = false; !complete; time += std::max(time / 20, 5us)) {
            const PackageIndex unused(m_path, no_limit);
            for (const PackageIndex *index : {&unused, &used}) {
                const SearchStop stop(nullptr, SearchStop::Clock::now() + time);
                const Answers answers = askAll(*index, stop);
                complete = answers.complete;
                stopped += !complete;
                QVERIFY(!index->failed());
                /* A row without its town would look as if the map doesn't know it */
                for (std::size_t i = 0; i < expected.rows.size(); i++) {
                    for (const Row &row : answers.rows[i].rows)
                        QVERIFY(std::ranges::find(expected.rows[i].rows, row) != expected.rows[i].rows.end());
                }
                QVERIFY(ids(index->find(query("lonely"), SearchStop())) == QList<qint64>{street(4)});
            }
        }
        qInfo("stopped %d times, complete after %lld us", stopped, static_cast<long long>(time.count()));
        QVERIFY(stopped > 20);
        QCOMPARE(takeLog(), QStringList());
    }

    /** It looks in larger and larger circles. What is close by is found first, and that is what matters most. */
    void stopsBetweenCircles() {
        const PlaceIndex::Nearest fuel{.center = {50.5, 8.5}, .distance = 5'000'000, .tags = {"amenity=fuel"}};
        const QList<qint64> all = ids(m_index->nearest(fuel, SearchStop()));
        QCOMPARE(all, (QList<qint64>{poi(2), poi(1)}));
        int only_close = 0;
        std::chrono::microseconds time(0);
        for (bool complete = false; !complete; time += std::max(time / 50, 2us)) {
            const PlaceIndex::Rows rows = m_index->nearest(fuel, SearchStop(nullptr, SearchStop::Clock::now() + time));
            complete = rows.complete;
            only_close += !complete && ids(rows) == all;
            QVERIFY(rows.rows.empty() || ids(rows) == all);
        }
        qInfo(
            "%d times only what is close by, complete after %lld us", only_close, static_cast<long long>(time.count()));
        QVERIFY(only_close > 0);
    }

    /** The limit of the index itself is no error if the result says that there may be more. Without that, the user
     * would hear that the map doesn't have the house. */
    void timeLimit() {
        const PackageIndex index(m_path, 0ms);
        const PlaceIndex::Rows rows = index.find(query("newport"), SearchStop());
        QVERIFY(rows.rows.empty() && !rows.complete && !index.failed());
        QVERIFY(!index.nearest({.center = {50.5, 8.5}}, SearchStop()).complete);
        QVERIFY(!index.streetsAround({50.511, 8.511}, 50, SearchStop()).complete);
        QVERIFY(!index.rows(std::array{poi(1)}, SearchStop()).complete);
        const PlaceIndex::Along fuel{.areas = {{{50, 8}, {51, 9}}}, .tags = {"amenity=fuel"}};
        QVERIFY(!index.along(fuel, SearchStop()).complete);
        QVERIFY(!index.failed());
        QCOMPARE(takeLog(), QStringList());

        const std::vector<qint64> some{street(1), poi(1)};
        const std::vector<std::function<void(const PackageIndex &, const SearchStop &)>> questions{
            [&](const PackageIndex &index, const SearchStop &stop) { index.houses(some, stop); },
            [&](const PackageIndex &index, const SearchStop &stop) { index.details(some, stop); },
            [&](const PackageIndex &index, const SearchStop &stop) { index.postcode("NP11AA", 6, stop); },
            [&](const PackageIndex &index, const SearchStop &) { index.has({"amenity=fuel"}); }};
        const std::atomic<bool> canceled = true;
        for (std::size_t i = 0; i < questions.size(); i++) {
            const PackageIndex slow(m_path, 0ms);
            if (i < 3) questions[i](slow, SearchStop(&canceled));
            QVERIFY(!slow.failed());
            questions[i](slow, SearchStop());
            QVERIFY2(slow.failed(), qPrintable(QString::number(i)));
            const QStringList messages = takeLog();
            QCOMPARE(messages.size(), 1);
            QVERIFY2(messages[0].contains("too much time"), qPrintable(messages[0]));
        }
    }

    /** The next question after the break tries it again. Each break is longer, somebody can have made such a file. */
    void breaksGetLonger() {
        const PackageIndex index(m_path, 0ms, 200ms);
        const std::vector<qint64> some{street(1)};
        for (const char *time : {" 0.2 s", " 0.4 s", " 0.8 s"}) {
            QStringList messages;
            QElapsedTimer timer;
            timer.start();
            while (messages.isEmpty() && timer.elapsed() < 10'000) {
                index.houses(some, SearchStop());
                QVERIFY(index.failed());
                messages = takeLog();
            }
            QCOMPARE(messages.size(), 1);
            QVERIFY2(messages[0].endsWith(time), qPrintable(messages[0]));
        }
    }

    /** A search has stopped the questions because they took too long. One of them can be bad luck. */
    void breakAfterSlowSearches() {
        const PackageIndex index(m_path, no_limit, 200ms);
        const auto isAsked = [&] { return !index.find(query("lonely"), SearchStop()).rows.empty(); };
        for (const bool is_fast : {false, false, true, false, false}) index.rate(is_fast);
        QVERIFY(!index.failed() && isAsked());
        index.rate(false);
        QVERIFY(index.failed());
        QStringList messages = takeLog();
        QCOMPARE(messages.size(), 1);
        QVERIFY2(messages[0].endsWith(" 0.2 s"), qPrintable(messages[0]));
        /* others that were running say the same */
        for (const bool is_fast : {false, true}) index.rate(is_fast);
        QCOMPARE(takeLog(), QStringList());
        /* the next one has to be enough, otherwise such a file still takes most of the time */
        QTRY_VERIFY(isAsked());
        QVERIFY(!index.failed());
        index.rate(false);
        messages = takeLog();
        QCOMPARE(messages.size(), 1);
        QVERIFY2(messages[0].endsWith(" 0.4 s"), qPrintable(messages[0]));
    }

    /** On a long drive the disk can be busy now and then, that has nothing to do with the last time */
    void oldBreaksDontCount() {
        const PackageIndex index(m_path, no_limit, 20ms);
        const auto rate = [&](int count) {
            for (int i = 0; i < count; i++) index.rate(false);
            const QStringList messages = takeLog();
            return messages.isEmpty() ? QString() : messages.join(' ').section("next try in ", 1);
        };
        for (int i = 0; i < 3; i++) {
            QCOMPARE(rate(PackageIndex::max_slow_searches), "0.02 s");
            QVERIFY(index.failed());
            QTest::qSleep(20 + 200 + 5);
            QVERIFY(!index.find(query("lonely"), SearchStop()).rows.empty());
            QCOMPARE(rate(PackageIndex::max_slow_searches - 1), QString());
            QVERIFY(!index.failed());
            index.rate(true);
        }
    }

    /** An old SD card right after the start, when everything else is read as well: the first try to open the file takes
     * too long. That doesn't switch off the search, and not each letter waits for the disk. */
    void slowDisk() {
        const PackageIndex index(m_path, no_limit, 1s);
        SlowDisk::forget();
        SlowDisk::set(800ms);
        const auto reset = qScopeGuard([] { SlowDisk::set(0ms); });
        QElapsedTimer timer;
        timer.start();
        index.open(SearchStop());
        QVERIFY2(timer.elapsed() >= 1900 && timer.elapsed() < 10'000, qPrintable(QString::number(timer.elapsed())));
        QVERIFY(index.failed());
        const QStringList messages = takeLog().filter("Can't search in");
        QCOMPARE(messages.size(), 1);
        QVERIFY2(messages[0].contains("next try in 1 s"), qPrintable(messages[0]));

        const std::size_t blocks = SlowDisk::blocks();
        for (int i = 0; i < 5; i++) QVERIFY(!index.find(query("lonely"), SearchStop()).complete);
        QVERIFY(index.failed());
        QCOMPARE(SlowDisk::blocks(), blocks);
        QCOMPARE(takeLog(), QStringList());

        /* what was read is in the memory now. The disk is faster now, so that the test ends soon. */
        SlowDisk::set(1ms);
        QTRY_COMPARE_WITH_TIMEOUT(ids(index.find(query("lonely"), SearchStop())), QList<qint64>{street(4)}, 20'000);
        QVERIFY(!index.failed());
        QCOMPARE(takeLog().filter("Can't search in"), QStringList());
    }

    /** The user types and doesn't wait for anything: this is no reason for a break */
    void slowDiskAndCanceled() {
        const PackageIndex index(m_path, no_limit);
        SlowDisk::forget();
        SlowDisk::set(20ms);
        const auto reset = qScopeGuard([] { SlowDisk::set(0ms); });
        PlaceIndex::Rows rows{.rows = {}, .complete = false};
        int letters = 0;
        for (; !rows.complete && letters < 200; letters++) {
            rows = index.find(query("lonely"), SearchStop().within(50ms));
            QVERIFY(!index.failed());
        }
        qInfo("results after %d letters", letters);
        QVERIFY(letters > 1);
        QCOMPARE(ids(rows), QList<qint64>{street(4)});
        QCOMPARE(takeLog(), QStringList());
    }

    /** Afterwards a search doesn't need the disk */
    void readsAhead() {
        const PackageIndex index(m_path, no_limit);
        SlowDisk::forget();
        QCOMPARE(SlowDisk::blocks(), 0u);
        const std::atomic<bool> canceled = true;
        index.readAhead(SearchStop(&canceled));
        QCOMPARE(SlowDisk::blocks(), 0u);
        index.open(SearchStop());
        const std::size_t opened = SlowDisk::blocks();
        QVERIFY(opened > 0);
        index.open(SearchStop());
        index.readAhead(SearchStop());
        const std::size_t blocks = SlowDisk::blocks();
        QVERIFY(blocks > opened);
        QVERIFY(!index.find(query("newport"), SearchStop()).rows.empty());
        QVERIFY(!index.nearest({.center = {50.5, 8.5}, .distance = 5'000'000}, SearchStop()).rows.empty());
        QVERIFY(!index.houses(std::vector<qint64>{street(1)}, SearchStop()).empty());
        QVERIFY(!index.details(std::vector<qint64>{poi(1)}, SearchStop()).empty());
        QCOMPARE(SlowDisk::blocks(), blocks);
        QCOMPARE(takeLog(), QStringList());
    }

    /** Two searches at the same time, and the second one can't open the file. The first connection still works. */
    void cannotBeOpenedTwice() {
        const QString path = write("twice.sqlite");
        const PackageIndex index(path, no_limit);
        std::atomic<bool> is_reading = false, go_on = false;
        std::thread reader([&] {
            index.vocabulary(
                [&](QStringView, int) {
                    is_reading = true;
                    while (!go_on) std::this_thread::sleep_for(1ms);
                },
                SearchStop());
        });
        while (!is_reading) std::this_thread::sleep_for(1ms);
        /* only looked at when it is opened */
        QFile file(path);
        const bool is_changed = file.open(QIODevice::ReadWrite) && file.seek(68) && file.write("none") == 4;
        file.close();

        const PlaceIndex::Rows stopped = index.find(query("lonely"), SearchStop().within(50ms));
        const bool has_failed = index.failed();
        PlaceIndex::Rows found;
        std::thread waiting([&] { found = index.find(query("lonely"), SearchStop()); });
        std::this_thread::sleep_for(20ms);
        go_on = true;
        reader.join();
        waiting.join();
        QVERIFY(is_changed);
        QVERIFY(stopped.rows.empty() && !stopped.complete && !has_failed);
        QCOMPARE(ids(found), QList<qint64>{street(4)});
        QCOMPARE(ids(index.find(query("lonely"), SearchStop())), QList<qint64>{street(4)});
        QVERIFY(!index.failed());
        QCOMPARE(takeLog().filter("Can't search").size(), 0);
    }

    /** A search, the address of a position and so on at the same time. The first ones of them open the file. */
    void threads() {
        const Answers expected = askAll(*m_index, SearchStop());
        int rounds = 0;
        for (int i = 0; i < 40 && rounds < 4; i++) {
            std::atomic<int> right = 0, wrong = 0;
            const PackageIndex index(m_path, no_limit);
            std::atomic<bool> canceled = false;
            std::vector<std::thread> threads;
            for (int i = 0; i < 4; i++) {
                threads.emplace_back([&] {
                    for (int n = 0; n < 3; n++) (askAll(index, SearchStop()) == expected ? right : wrong)++;
                });
            }
            threads.emplace_back([&] {
                while (!canceled) askAll(index, SearchStop(&canceled));
                wrong += index.failed();
            });
            threads.emplace_back([&] {
                std::this_thread::sleep_for(rounds * 1ms);
                canceled = true;
            });
            for (std::thread &thread : threads) thread.join();
            const QStringList messages = takeLog();
            /* On a busy computer, and with a sanitizer, the time to open it isn't always enough. Then it has a break,
             * and there are no answers. */
            if (!messages.filter("it needs too much time").isEmpty()) continue;
            QCOMPARE(messages, QStringList());
            QCOMPARE(wrong, 0);
            QCOMPARE(right, 12);
            rounds++;
        }
        QCOMPARE(rounds, 4);
    }

    /** All of them have to end, and there is still only one message */
    void threadsFail() {
        for (const bool is_missing : {true, false}) {
            const QString path = is_missing ? m_folder.filePath("missing.sqlite")
                                            : write("bad_list.sqlite", "update house set list=x'0105' where street=2;");
            const PackageIndex index(path, no_limit);
            std::vector<std::thread> threads;
            for (int i = 0; i < 4; i++) {
                threads.emplace_back([&] {
                    while (!index.failed()) askAll(index, SearchStop());
                });
            }
            for (std::thread &thread : threads) thread.join();
            QVERIFY(index.find(query("newport"), SearchStop()).rows.empty());
            QCOMPARE(takeLog().size(), 1);
        }
    }

    /** It can be where somebody lives. Also not with the level "debug", which is on in this test. */
    void typedTextIsNotLogged() {
        all_messages.clear();
        for (const char *change :
             {"", "delete from meta;", "update house set list=x'01ff';", "pragma user_version=2000;",
              "drop table detail;", "update words_data set block=x'00' where id>10;"}) {
            const PackageIndex index(write("log.sqlite", change), no_limit);
            for (const char *text :
                 {"geheimweg", "GEHEIMWEG*", "\"geheimweg", "geheimweg\"|geheimweg", "geheimweg)",
                  "geheimweg+NEAR+geheimweg", "GEHEIMWEG"}) {
                askAll(index, SearchStop(), text);
                std::vector<qint64> all;
                for (qint64 i = 0; i < 40; i++) all.push_back(i);
                index.houses(all, SearchStop());
                index.details(all, SearchStop());
            }
        }
        QVERIFY(all_messages.size() >= 5);
        for (const QString &message : std::as_const(all_messages))
            QVERIFY2(!message.contains("geheim", Qt::CaseInsensitive), qPrintable(message));
    }

    void randomDamage() {
        QFile file(m_path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray good = file.readAll();
        QRandomGenerator random(static_cast<quint32>(qEnvironmentVariableIntValue("NAVIT_TEST_FUZZ_SEED") + 1));
        const int seconds = qEnvironmentVariableIntValue("NAVIT_TEST_FUZZ_SECONDS");
        const QString path = m_folder.filePath("damaged.sqlite");
        QElapsedTimer timer;
        timer.start();
        int count = 0, failed = 0;
        for (; count < 200 || timer.elapsed() < 1000 * seconds; count++) {
            QByteArray data = good;
            for (int i = count % 3 ? random.bounded(1, 100) : 1; i > 0; i--) {
                qsizetype place = random.bounded(data.size());
                /* the beginning of a page tells where everything else is */
                if (i % 2) place = place / 4096 * 4096 + random.bounded(100);
                data[place] = static_cast<char>(random.bounded(256));
            }
            /* most files would be refused because of a few bytes */
            data.replace(0, 100, good.first(100));
            QFile damaged(path);
            QVERIFY(damaged.open(QIODevice::WriteOnly));
            QCOMPARE(damaged.write(data), data.size());
            damaged.close();
            {
                const PackageIndex index(path);
                const Answers answers = askAll(index, SearchStop());
                for (const PlaceIndex::Rows &rows : answers.rows) {
                    for (const Row &row : rows.rows)
                        QVERIFY(std::abs(row.position.lat) <= 90 && std::abs(row.position.lng) <= 180);
                }
                failed += index.failed();
                QVERIFY(takeLog().filter("Can't search in").size() == index.failed());
            }
        }
        qInfo("%d files, %d of them can't be used", count, failed);
        QVERIFY(failed > count / 4 && failed < count);
    }

#pragma endregion
#ifdef NAVIT_TEST_PLUGIN
#pragma region Package

    PackageFolder package(const char *region = "xx-one") const {
        PackageFolder ret(region);
        QFile file(m_path);
        if (file.open(QIODevice::ReadOnly)) ret.search = file.readAll();
        ret.describeFiles();
        return ret;
    }
    Map open(const PackageFolder &package, QString *problem = nullptr) {
        static int count = 0;
        const QString folder = m_folder.filePath(QString("package%1").arg(count++));
        return package.write(folder) ? Map::open({.type = "package", .path = folder}, problem) : Map();
    }

    /** @return The package that should have the places in its area, but can't be searched */
    static QString failedNearby(const Map &map) {
        const GeoCoord inside{48.5, 11.5}; /* see PackageFolder */
        return search_pois(
                   MapCollection({map}), {.center = {*from_geo(projection_mg, inside), projection_mg}},
                   [](const PoiResult &) {}, [] { return true; })
            .failed.join(u',');
    }

    /** Has to be the first one, nothing removes a plugin */
    void packageWithoutThePlugin() {
        QVERIFY(PluginRegistry::instance().add("map_pmtiles"));
        QString problem;
        const Map map = open(package(), &problem);
        QVERIFY(map.isActive() && !map.isActive(MapUse::Search));
        QCOMPARE(problem, "");
        QCOMPARE(takeLog(), QStringList());
    }

    void packageWithTheIndex() {
        QVERIFY(PluginRegistry::instance().add("map_package"));
        QString problem;
        Map map = open(package(), &problem);
        QVERIFY(map && !map.driver().placeIndex());
        QCOMPARE(problem, "");
        const Map search = map.forUse(MapUse::Search);
        QVERIFY(search && search == map.withDriver(search.id()));
        QVERIFY(search.id() != map.id() && search.package() == map.package());
        const PlaceIndex *index = search.driver().placeIndex();
        QVERIFY(index);
        QCOMPARE(ids(index->find(query("lonely"), SearchStop())), QList<qint64>{street(4)});
        QVERIFY(!search.driver().supports(MapUse::Display) && !search.driver().supports(MapUse::Streets));

        /* who doesn't know the index finds nothing in it */
        const std::vector<Map> maps{search};
        QVERIFY(!MapCursor(maps).next());
        QVERIFY(!SingleItem(maps, {.type = type_none, .map = search.id()}));
        int found = 0;
        SearchResult country;
        search_maps(
            maps, {.level = SearchLevel::Town, .text = "Newport", .parent = country}, [&](SearchResult) { found++; },
            [] { return true; });
        search_pois(
            MapCollection(maps), {.center = {{0, 0}, projection_mg}}, [&](PoiResult) { found++; }, [] { return true; });
        QCOMPARE(found, 0);
        QCOMPARE(find_address(maps, {0, 0}, projection_mg).town, "");

        /* one switch for the whole package */
        map.setActive(false);
        QVERIFY(!map.isActive(MapUse::Search));
        map.setActive(true, MapUse::Search);
        QVERIFY(map.isActive(MapUse::Search) && !map.isActive());
        QCOMPARE(takeLog(), QStringList());
    }

    void packageWithoutItsIndex() {
        QVERIFY(PluginRegistry::instance().add("map_package"));
        const QString path = open(package()).options().path;
        QVERIFY(QFile::remove(path + "/search.sqlite"));
        QString problem;
        const Map map = Map::open({.type = "package", .path = path}, &problem);
        QVERIFY(map.isActive() && !map.isActive(MapUse::Search));
        QVERIFY(problem.startsWith("Testland, search: "));
        QCOMPARE(failedNearby(map), "Testland");
        /* the user doesn't want to search in it */
        Map(map).setActive(false, MapUse::Search);
        QCOMPARE(failedNearby(map), "");
    }

    /** A copy that was interrupted: the other package is searched, and the user sees why something is missing */
    void damagedPackageBesideAnother() {
        for (const char *plugin : {"map_pmtiles", "map_package"}) QVERIFY(PluginRegistry::instance().add(plugin));
        PackageFolder folder = package("xx-damaged");
        folder.set("name.en", "Brokenland");
        const QString path = open(folder).options().path;
        QFile file(path + "/search.sqlite");
        const auto openAll = [&] {
            const QString good = open(package()).options().path;
            return MapCollection::open({{.type = "package", .path = good}, {.type = "package", .path = path}});
        };
        const auto find = [](const MapCollection &maps) {
            TextSearch search;
            TextRequest request{.text = "newport", .center = {50.5, 8.5}, .time_limit = 1h};
            request.failed_regions = maps.regionsWithoutSearch();
            return search.find(maps.maps(MapUse::Search), request, std::atomic<bool>(false));
        };
        PlaceResults results = find(openAll());
        QCOMPARE(results.searched, (QStringList{"Testland", "Brokenland"}));
        QCOMPARE(results.failed, QStringList());
        for (const bool is_missing : {false, true}) {
            QVERIFY(is_missing ? file.remove() : file.resize(file.size() / 2));
            const MapCollection maps = openAll();
            QCOMPARE(maps.maps(MapUse::Search).size(), 1u);
            results = find(maps);
            QVERIFY(!results.places.empty() && results.is_complete);
            QCOMPARE(results.searched, QStringList{"Testland"});
            QCOMPARE(results.failed, QStringList{"Brokenland"});
            /* a street only needs the ones that are nearby */
            QCOMPARE(maps.regionsWithoutSearch({47.99, 11.5}, 5'000), QStringList{"Brokenland"});
            QCOMPARE(maps.regionsWithoutSearch({47.9, 11.5}, 5'000), QStringList());
            /* the user doesn't want to search in it */
            Map(maps.all()[1]).setActive(false, MapUse::Search);
            QCOMPARE(maps.regionsWithoutSearch(), QStringList());
        }
        /* a package that never had an index isn't damaged */
        folder.set("parts.1", QJsonValue(QJsonValue::Undefined));
        QVERIFY(VectorMap::Archive::writeFile(path + "/manifest.json", QJsonDocument(folder.manifest).toJson()));
        const MapCollection maps = openAll();
        QCOMPARE(maps.all().size(), 2u);
        QCOMPARE(maps.regionsWithoutSearch(), QStringList());
    }

    /** The lists of the user interface with the real index, see also testPoiSearch.cpp */
    void placesNearby() {
        for (const char *plugin : {"map_pmtiles", "map_package", "map_textfile"})
            QVERIFY(PluginRegistry::instance().add(plugin));
        const QString path = m_folder.filePath("nearby.txt");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(
            "8.5001 50.5000 type=poi_fuel label=\"Other Garage\"\n"
            "9.5000 50.5000 type=poi_fuel label=\"Garage Outside\"\n");
        file.close();
        const Map other = Map::open({.type = "textfile", .path = path});
        PackageFolder folder = package();
        folder.set("area", PackageFolder::area({{8, 50}, {9, 50}, {9, 51}, {8, 51}, {8, 50}}));
        const auto nearby = [&](const Map &map, double lng, const char *type) {
            const MapCollection maps({other, map});
            PoiRequest request{.center = {*from_geo(projection_mg, {50.5, lng}), projection_mg}, .distance = 5000};
            request.type = ItemType::fromName(type);
            QStringList ret;
            search_pois(
                maps, request, [&](const PoiResult &poi) { ret << poi.name + ": " + poi.address.toString(); },
                [] { return true; });
            return ret;
        };
        const Map map = open(folder);
        QVERIFY(map && other);
        QCOMPARE(
            nearby(map, 8.5, "poi_fuel"),
            (QStringList{"Newport Garage: Near Station Road, Newport", "Shell: High Street 12, Castle, Newport"}));
        QCOMPARE(nearby(map, 8.5, "poi_car_parking"), QStringList{"City Car Park: Newport"}); /* not the private one */
        QCOMPARE(nearby(map, 8.5, "poi_hotel"), QStringList());
        QCOMPARE(nearby(map, 9.5, "poi_fuel"), QStringList{"Garage Outside: "});
        QCOMPARE(takeLog(), QStringList());

        folder.search.replace(4096, 4096 * 3, QByteArray(4096 * 3, '\xff'));
        QCOMPARE(nearby(open(folder), 8.5, "poi_fuel"), QStringList{"Other Garage: "});
        QCOMPARE(takeLog().filter("Can't search in").size(), 1);
    }

    /** From the real files: the numbers and towns of the index, the streets of the tiles and of the data for routes */
    void addressOfAPlace() {
        for (const char *plugin : {"map_pmtiles", "map_package"}) QVERIFY(PluginRegistry::instance().add(plugin));
        /* there is no plugin for the routes if Navit was built without Valhalla */
        const bool has_routes = PluginRegistry::instance().add("routing_valhalla");
        PackageFolder folder = package();
        folder.set("area", PackageFolder::area({{-31, 45}, {9, 45}, {9, 51}, {-31, 51}, {-31, 45}}));
        const TileAddress tile = VectorMap::tileAt(*from_geo(projection_mg, {50.505, 8.505}), 14);
        folder.archive.tile(tile) = VectorMap::layer(
            {{VectorMap::Kind::Lines,
              {{"type", "street_pedestrian"}, {"name", "Market Walk"}},
              {{{0, 900}, {4096, 900}}}},
             {VectorMap::Kind::Lines, {{"type", "street_1_city"}}, {{{0, 910}, {4096, 910}}}}});
        folder.describeFiles();
        const auto find = [](const Map &map, Point2i place) {
            return find_address({map.forUse(MapUse::Search)}, place, projection_mg).toString();
        };
        const Point2i house = *from_geo(projection_mg, {50.51112, 8.51121}),
                      estimated = *from_geo(projection_mg, {50.5114, 8.5115}),
                      street = VectorMap::toMap(tile, {2000, 912}),
                      road = *from_geo(projection_mg, {45.15005, -30.025});
        const Map map = open(folder);
        QVERIFY(map);
        QCOMPARE(find(map, house), "High Street 1, NP1 1AA Castle");
        QVERIFY(!find(map, estimated).startsWith("High Street 5"));
        QVERIFY2(find(map, street).startsWith("Market Walk, "), qPrintable(find(map, street)));
        QCOMPARE(find(map, road), has_routes ? "High Street" : "");
        QCOMPARE(takeLog(), QStringList());

        /* the rest of the package is still used, and nobody can read in the log where somebody was */
        folder.search.replace(4096, 4096 * 3, QByteArray(4096 * 3, '\xff'));
        const Map damaged = open(folder);
        {
            const std::lock_guard lock(log_mutex);
            all_messages.clear();
        }
        for (int i = 0; i < 2; i++) QCOMPARE(find(damaged, street), "Market Walk");
        QCOMPARE(takeLog().filter("Can't search in").size(), 1);
        QCOMPARE(all_messages.size(), 1);

        /* the copy of the package has stopped before the end of the file, so there is no index at all */
        const QString path = open(folder).options().path;
        QVERIFY(QFile::resize(path + "/search.sqlite", folder.search.size() / 2));
        Map cut = Map::open({.type = "package", .path = path});
        QVERIFY(cut && !cut.isActive(MapUse::Search));
        const auto address = [&] {
            return find_address(address_maps(MapCollection({cut})), street, projection_mg).toString();
        };
        QCOMPARE(address(), "Market Walk");
        cut.setActive(false, MapUse::Search);
        QCOMPARE(address(), "");
        QCOMPARE(address_maps(MapCollection({map})), std::vector<Map>{map.forUse(MapUse::Search)});
        takeLog();
    }

    void packagesThatCannotBeSearched_data() {
        QTest::addColumn<QString>("path");
        QTest::addColumn<QJsonValue>("value");
        QTest::addColumn<QString>("problem");
        const QString too_old = "Testland, search: this version of Navit is too old";
        QTest::newRow("newer words") << "parts.1.normaliser" << QJsonValue(normaliser_version + 1) << too_old;
        QTest::newRow("later format") << "parts.1.version" << QJsonValue("2.0") << too_old;
        QTest::newRow("no search") << "parts.1.part" << QJsonValue("something") << "";
    }
    /** The rest of the package is used, and the other one can be searched */
    void packagesThatCannotBeSearched() {
        QFETCH(QString, path);
        QFETCH(QJsonValue, value);
        QFETCH(QString, problem);
        QVERIFY(PluginRegistry::instance().add("map_package"));
        QString found;
        const Map map = open(package().set(path, value), &found);
        QVERIFY(map.isActive() && !map.isActive(MapUse::Search));
        QCOMPARE(found, problem);
        QCOMPARE(failedNearby(map), "Testland");
        QVERIFY(open(package()).isActive(MapUse::Search));
    }

    /** Somebody types quickly while other builds of the package are installed. For ThreadSanitizer. */
    void typesWhileMapsAreReplaced() {
        QVERIFY(PluginRegistry::instance().add("map_package"));
        const PackageFolder folder = package();
        SearchService service;
        const auto shown = [](const PlaceResults &results) {
            QStringList ret;
            for (const FoundPlace &place : results.places) ret += place.name + u'|' + place.context;
            return ret;
        };
        QStringList expected;
        int found = 0, wrong = 0;
        bool is_answered = true;
        connect(&service, &SearchService::placesFound, this, [&](const PlaceResults &results) {
            ++found;
            /* also if there is a second answer, or one after cancel() */
            wrong += is_answered || shown(results) != expected || !results.failed.isEmpty() || !results.is_complete;
            is_answered = true;
        });
        /* what each text has if nobody is in a hurry */
        std::vector<std::pair<TextRequest, QStringList>> texts;
        {
            const std::vector<Map> maps{open(folder).forUse(MapUse::Search)};
            TextSearch text_search;
            const std::atomic<bool> canceled = false;
            for (const QString &text : {"newport high street", "lonely lane", "westshire"}) {
                for (qsizetype size = 4; size <= text.size(); size++) {
                    TextRequest request{.text = text.first(size), .center = {50.5, 8.5}, .time_limit = 1h};
                    const QStringList results = shown(text_search.find(maps, request, canceled));
                    texts.emplace_back(std::move(request), results);
                }
            }
        }
        const auto type = [&](const std::vector<Map> &maps, std::size_t i) {
            expected = texts[i % texts.size()].second;
            is_answered = false;
            service.searchText(maps, texts[i % texts.size()].first);
        };
        QStringList paths;
        Map map;
        for (int i = 0; i < 300; i++) {
            if (i % 30 == 0) {
                map = open(folder);
                paths += map.options().path;
            }
            const std::vector<Map> maps{map.forUse(MapUse::Search)};
            is_answered = true;
            if (i % 10 == 0)
                service.prepareText(maps);
            else if (i % 13 == 0)
                service.cancel();
            else
                type(maps, static_cast<std::size_t>(i) * 7); /* others than the last one */
            if (i % 7 == 0)
                QTRY_VERIFY(!service.isRunning());
            else
                QTest::qWait(i % 3);
        }
        QSignalSpy finished(&service, &SearchService::finished);
        type({map.forUse(MapUse::Search)}, 0);
        QVERIFY(finished.wait(10'000));
        QVERIFY(is_answered);
        qInfo("%d searches had results", found);
        QVERIFY(found > 0);
        QCOMPARE(wrong, 0);
        map = {};
        /* nobody has a file open any more */
        const auto isClosed = [](const QString &file) { return !QFile::exists(file) || QFile::remove(file); };
        for (const QString &path : paths) QTRY_VERIFY(isClosed(path + "/search.sqlite"));
        QCOMPARE(takeLog(), QStringList());
    }

    /** The map is still drawn after the search has failed, and the file is closed with the last map */
    void packageWithADamagedIndex() {
        QVERIFY(PluginRegistry::instance().add("map_package"));
        PackageFolder folder = package();
        folder.search.replace(4096, 4096 * 3, QByteArray(4096 * 3, '\xff'));
        Map map = open(folder);
        const QString path = map.options().path;
        Map search = map.forUse(MapUse::Search);
        QCOMPARE(takeLog(), QStringList());
        QVERIFY(search.driver().placeIndex()->find(query("newport"), SearchStop()).rows.empty());
        QVERIFY(search.driver().placeIndex()->failed());
        const std::vector<Map> maps{map};
        QVERIFY(MapCursor(maps).next());
        search = {};
        map = {};
        QVERIFY(QFile::remove(path + "/search.sqlite"));
    }

#pragma endregion
#endif
};

QTEST_GUILESS_MAIN(TestPackageIndex)
#include "testPackageIndex.moc"
