#include <algorithm>
#include <chrono>
#include <memory>
#include <thread>

#include <QSemaphore>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include "core/address.h"
#include "core/region_package.h"
#include "core/search_service.h"
#include "map_fixture.h"
#include "place_index_fixture.h"
#include "recording_map.h"

using namespace std::chrono_literals;

namespace {

using Type = PlaceIndex::Type;
using Log = RecordingMap::Log;
using Square = std::pair<GeoCoord, GeoCoord>;

/** @brief A package whose tiles are a text file, and whose index is in the memory */
class TestPackage : public MapDriver {
   public:
    TestPackage(std::shared_ptr<const PlaceIndex> index, const Map &tiles, std::shared_ptr<Log> log)
        : m_index(std::move(index)), m_tiles(tiles, std::move(log)) {}

    bool supports(MapUse use) const override { return use == MapUse::Search || use == MapUse::Display; }
    std::unique_ptr<ItemReader> read(const std::optional<MapSelection> &selection) const override {
        return m_tiles.read(selection);
    }
    const PlaceIndex *placeIndex() const override { return m_index.get(); }

    /** @param area What it has completely */
    static Map of(
        std::shared_ptr<const PlaceIndex> index, const Map &tiles, const Square &area,
        std::shared_ptr<Log> log = std::make_shared<Log>()) {
        const auto &[a, b] = area;
        auto package = std::make_shared<RegionPackage>();
        package->names["en"] = "Testland";
        package->area = {{{a, {a.lat, b.lng}, b, {b.lat, a.lng}, a}}};
        package->bounds = CoordRect::at(*from_geo(projection_mg, a));
        package->bounds.extend(*from_geo(projection_mg, b));
        return {
            std::make_shared<TestPackage>(std::move(index), tiles, std::move(log)),
            {.type = "package", .path = "testland"},
            std::move(package)};
    }

   private:
    const std::shared_ptr<const PlaceIndex> m_index;
    const RecordingMap m_tiles;
};

/** @brief An index that is so slow that its questions are always stopped, from one of them on */
class SlowIndex : public MemoryPlaceIndex {
   public:
    int fast_questions = 0; /**< So many are answered at once */
    mutable std::atomic<int> slow_searches = 0, fast_searches = 0;

    Rows nearest(const Nearest &query, const SearchStop &stop) const override {
        wait(stop);
        return MemoryPlaceIndex::nearest(query, stop);
    }
    Rows streetsAround(const GeoCoord &center, double distance, const SearchStop &stop) const override {
        wait(stop);
        return MemoryPlaceIndex::streetsAround(center, distance, stop);
    }
    std::vector<House> houses(std::span<const qint64> streets, const SearchStop &stop) const override {
        wait(stop);
        return MemoryPlaceIndex::houses(streets, stop);
    }
    void rate(bool is_fast) const override { ++(is_fast ? fast_searches : slow_searches); }

   private:
    mutable std::atomic<int> m_questions = 0;

    void wait(const SearchStop &stop) const {
        if (++m_questions <= fast_questions) return;
        while (!stop.isDue()) std::this_thread::sleep_for(1ms);
    }
};

const Square testland{{49.5, 9.5}, {50.45, 10.5}};

/** 0.0001 degrees are 11 m to the north and 7 m to the east */
template <class Index>
std::shared_ptr<Index> addTestland(std::shared_ptr<Index> index) {
    const auto place = [&](const char *type, const char *name, GeoCoord position, PlaceIndex::Row more = {}) {
        more.item = ItemType::fromName(type);
        more.names = {name};
        more.country = "DE";
        more.position = position;
        index->add(std::move(more));
    };
    place("town_label_2e5", "Bigtown", {50, 10}, {.postcode = "10115"});
    place("district_label", "Suburb", {50.03, 10}, {.town = "Bigtown", .town_id = index->entries.front().row.id});
    place("town_label_2e3", "Village", {50.2, 10}, {.postcode = "36001"});
    place("town_label_2e2", "Quiet\n Hamlet", {50.4, 10});
    /* a farm has no type, and nobody lives on a rock */
    place("", "Lonely Farm", {50.3, 10.3});
    place("town_label_2e0", "Rock", {50.3, 10.3});

    const auto street = [&](const char *name, std::vector<PlaceIndex::House> houses) {
        index->add({.type = Type::Street, .names = {name}, .position = houses[0].position, .has_numbers = true})
            .houses = std::move(houses);
    };
    street(
        "Main Street", {{.number = "12", .position = {50.0002, 10.0002}, .postcode = "10117"},
                        {.number = "14", .position = {50.0002, 10.0020}, .postcode = {}, .estimated = true},
                        {.number = "16", .position = {50.0002, 10.0060}, .postcode = {}, .estimated = true},
                        {.number = "18", .position = {50.0002, 10.0061}},
                        {.number = "29-31", .position = {50.0002, 9.9980}}});
    street(
        "Side Road", {{.number = "2", .position = {50.00018, 10.0030}, .postcode = "10119"},
                      {.number = "4", .position = {50.00018, 10.0040}, .postcode = "10119", .estimated = true}});
    return index;
}
std::shared_ptr<MemoryPlaceIndex> testlandIndex() { return addTestland(std::make_shared<MemoryPlaceIndex>()); }

/** The tiles have the same towns, and no numbers with their street. The points have to be the first ones. */
constexpr const char *testland_tiles =
    "10.0000 50.0000 type=town_label_2e5 label=Bigtown\n"
    "10.0000 50.2000 type=town_label_2e3 label=Village\n"
    "10.0002 50.0002 type=house_number house_number=12\n"
    "type=street_2_city label=\"Main Street\"\n9.9900 50.0001\n10.0100 50.0001\n"
    "type=street_1_city\n9.9900 50.0050\n10.0100 50.0050\n"
    "type=street_1_city label=\"Long Lane\"\n9.9900 50.0055\n10.0100 50.0055\n"
    "type=street_pedestrian label=\"Market Walk\"\n9.9900 50.0150\n10.0100 50.0150\n"
    /* as in the data for routes */
    "type=street_service street_name=\"Back Lane\"\n9.9900 50.0250\n10.0100 50.0250\n"
    "type=street_4_land street_name_systematic=B10\n9.9900 50.2005\n10.0100 50.2005\n"
    "type=street_1_land\n10.2900 50.3000\n10.3100 50.3000\n";

Point2i at(double lat, double lng) { return *from_geo(projection_mg, {lat, lng}); }

}  // namespace

/** The address of a place in a package, see also testSearch.cpp for the other maps */
class TestAddress : public QObject {
    Q_OBJECT

    QTemporaryDir m_dir;
    int m_files = 0;

    Map textMap(const char *content) {
        QFile file(m_dir.filePath(QString::number(m_files++)));
        if (!file.open(QIODevice::WriteOnly) || file.write(content) < 0) return {};
        file.close();
        return MapFixture::open("textfile", file.fileName());
    }
    Map package(
        std::shared_ptr<const PlaceIndex> index, const char *tiles = testland_tiles, const Square &area = testland) {
        return TestPackage::of(std::move(index), textMap(tiles), area);
    }
    static QString find(const std::vector<Map> &maps, double lat, double lng) {
        return find_address(maps, at(lat, lng), projection_mg).toString();
    }

   private slots:
    void initTestCase() {
        QVERIFY(MapFixture::init());
        QVERIFY(m_dir.isValid());
    }

    void addresses_data() {
        QTest::addColumn<double>("lat");
        QTest::addColumn<double>("lng");
        QTest::addColumn<QString>("address");
        const auto row = [](const char *name, double lat, double lng, const char *address) {
            QTest::newRow(name) << lat << lng << address;
        };
        row("house", 50.00021, 10.0002, "Main Street 12, 10117 Bigtown, Germany");
        /* Main Street is only 2 m away, and the house 7 m */
        row("house at a corner", 50.00012, 10.0030, "Side Road 2, 10119 Bigtown, Germany");
        row("several numbers", 50.0002, 9.9980, "Main Street 29-31, Bigtown, Germany");
        row("the number is only estimated", 50.0002, 10.0020, "Main Street, Bigtown, Germany");
        /* number 18 is 7 m away */
        row("beside one that is estimated", 50.0002, 10.0060, "Main Street, Bigtown, Germany");
        row("closer than one that is estimated", 50.0002, 10.00607, "Main Street 18, Bigtown, Germany");
        /* Main Street is closer */
        row("estimated number at a corner", 50.00012, 10.0040, "Side Road, Bigtown, Germany");
        row("street", 50.0001, 9.9950, "Main Street, Bigtown, Germany");
        row("near a street", 50.0020, 9.9950, "Near Main Street, Bigtown, Germany");
        row("road without a name", 50.0050, 10.0000, "Long Lane, Bigtown, Germany");
        row("pedestrian street", 50.0150, 10.0000, "Market Walk, Bigtown, Germany");
        row("name from the routes", 50.0250, 10.0000, "Back Lane, Suburb, Bigtown, Germany");
        row("district without a street", 50.0320, 10.0000, "Suburb, Bigtown, Germany");
        row("road with a number", 50.2005, 10.0000, "B10, 36001 Village, Germany");
        row("village without a street", 50.1930, 10.0000, "36001 Village, Germany");
        row("outside of the village", 50.2500, 10.0000, "Near Village, Germany");
        row("hamlet, its name has a line break", 50.4000, 10.0000, "Quiet Hamlet, Germany");
        row("only a farm and a rock", 50.3000, 10.3000, "");
        row("nowhere", 49.7000, 9.7000, "");
        row("beyond the border", 50.4600, 10.0000, "Near Quiet Hamlet, Germany");
        row("on the other side of the earth", -50.0000, -170.0000, "");
    }
    void addresses() {
        QFETCH(const double, lat);
        QFETCH(const double, lng);
        QTEST(find({package(testlandIndex())}, lat, lng), "address");
        /* another map doesn't change anything if it has nothing there, or if it isn't there */
        const Map other = textMap("12.0 50.0 type=town_label_2e3 label=Faraway\n");
        QTEST(find({other, package(testlandIndex())}, lat, lng), "address");
    }

    /** The projection of the user interface doesn't have to be the one of the map */
    void otherProjections() {
        const Point2i place = *from_geo(projection_garmin, {50.00021, 10.0002});
        QCOMPARE(
            find_address({package(testlandIndex())}, place, projection_garmin).toString(),
            "Main Street 12, 10117 Bigtown, Germany");
    }

    /** At a border the right town can be missing. Then the index has the closest one, which can be far away. */
    void townOfADistrictIsFarAway_data() {
        QTest::addColumn<QString>("type");
        QTest::addColumn<double>("lat");
        QTest::addColumn<bool>("is_known");
        QTest::addColumn<QString>("address");
        /* one degree is 111 km */
        QTest::newRow("close") << "town_label_2e4" << 50.08 << true << "Suburb, Bigtown, Germany";
        QTest::newRow("just not around the place") << "town_label_2e4" << 50.0895 << true << "Suburb, Bigtown, Germany";
        QTest::newRow("too far") << "town_label_2e4" << 50.14 << true << "Suburb, Germany";
        QTest::newRow("very large city") << "town_label_5e6" << 50.2 << true << "Suburb, Bigtown, Germany";
        QTest::newRow("too far for that as well") << "town_label_5e6" << 50.6 << true << "Suburb, Germany";
        QTest::newRow("not in the index") << "town_label_2e4" << 50.08 << false << "Suburb, Germany";
    }
    void townOfADistrictIsFarAway() {
        QFETCH(const QString, type);
        QFETCH(const double, lat);
        QFETCH(const bool, is_known);
        const auto index = std::make_shared<MemoryPlaceIndex>();
        const qint64 town = index
                                ->add(
                                    {.item = ItemType::fromName(type.toStdString()),
                                     .names = {"Bigtown"},
                                     .country = "DE",
                                     .position = {lat, 10}})
                                .row.id;
        /* it isn't the right one only because it is closer */
        index->add({.item = type_town_label_2e2, .names = {"Hamlet"}, .country = "DE", .position = {50.05, 10}});
        index->add(
            {.item = type_district_label,
             .names = {"Suburb"},
             .town = "Bigtown",
             .town_id = is_known ? town : 0,
             .country = "DE",
             .position = {50, 10}});
        QTEST(find({package(index, "0 0 type=town_label label=Null\n")}, 49.9990, 10), "address");
    }

    /** Each question to the index and the tiles can need the disk */
    void readsLittle() {
        const auto index = testlandIndex();
        int questions = 0;
        index->asked = [&] { questions++; };
        const auto log = std::make_shared<Log>();
        const std::vector<Map> maps = {TestPackage::of(index, textMap(testland_tiles), testland, log)};
        /* the streets, the numbers of all of them, and the places */
        QVERIFY(find(maps, 50.00012, 10.0030).startsWith("Side Road 2"));
        QCOMPARE(std::exchange(questions, 0), 3);
        QCOMPARE(log->count(), 0);
        QVERIFY(find(maps, 50.0001, 9.9950).startsWith("Main Street"));
        QVERIFY(log->count() > 0);

        /* somewhere else its file isn't even opened */
        questions = 0;
        QCOMPARE(find(maps, 48.0, 10.0), "");
        QCOMPARE(questions, 0);
    }

    /** The street of one map with the town of another one would be an address that doesn't exist */
    void packageAndAnotherMap_data() {
        QTest::addColumn<QByteArray>("other");
        QTest::addColumn<double>("lat");
        QTest::addColumn<QString>("address");
        const char *town = "10.0000 50.0000 type=town_label_2e5 label=Othertown town_postal=99999\n";
        const auto row = [&](const char *name, const QByteArray &other, double lat, const char *address) {
            QTest::newRow(name) << town + other << lat << address;
        };
        row("the package has a house", "type=street_1_city label=Other\n9.99 50.0002\n10.01 50.0002\n", 50.0002,
            "Main Street 12, 10117 Bigtown, Germany");
        row("the other one has a house",
            "10.0002 50.0056 type=house_number house_number=7 street_name=\"Other Lane\" postal=99998\n", 50.0056,
            "Other Lane 7, 99998 Othertown");
        row("the same street in both", "type=street_1_city label=\"Long Ln.\"\n9.99 50.00555\n10.01 50.00555\n",
            50.0056, "Long Lane, Bigtown, Germany");
        row("the other one has another street that is closer",
            "type=street_1_city label=Mews\n9.99 50.0052\n10.01 "
            "50.0052\n",
            50.0052, "Mews, Othertown");
        row("the package has no street there", "type=street_1_city label=Mews\n9.99 50.0320\n10.01 50.0320\n", 50.0321,
            "Mews, Othertown");
        row("towns with other names", "10.0000 50.2000 type=town_label_2e3 label=Pentref\n", 50.1930,
            "36001 Village, Germany");
        row("only the other one has the village", "10.0000 50.1000 type=town_label_2e3 label=Pentref\n", 50.1000,
            "Pentref");
        /* that can be on the other side of a border, although it is right at the place */
        row("the place is outside of the town of the package", "10.0000 50.2500 type=town_label_2e3 label=Pentref\n",
            50.2500, "Near Village, Germany");
        row("a street that is further away",
            "10.0000 50.2500 type=town_label_2e3 label=Pentref\n"
            "type=street_1_city label=Mews\n9.99 50.2520\n10.01 50.2520\n",
            50.2500, "Near Village, Germany");
        row("a street that is further away in the same town",
            "10.0000 50.2000 type=town_label_2e3 label=Village\n"
            "type=street_1_city label=Mews\n9.99 50.2520\n10.01 50.2520\n",
            50.2500, "Near Mews, Village");
    }
    void packageAndAnotherMap() {
        QFETCH(const QByteArray, other);
        QFETCH(const double, lat);
        const Map a = package(testlandIndex()), b = textMap(other);
        QTEST(find({a, b}, lat, 10.0002), "address");
        QTEST(find({b, a}, lat, 10.0002), "address");
    }

    /** The other maps can be large and slow */
    void otherMapsAreOnlyReadIfTheyCanHelp() {
        const auto log = std::make_shared<Log>();
        const Map other(std::make_shared<RecordingMap>(textMap("10 50 type=town_label label=Other\n"), log), {});
        const std::vector<Map> maps = {other, package(testlandIndex())};
        QVERIFY(find(maps, 50.0002, 10.0002).startsWith("Main Street 12"));
        QCOMPARE(log->count(), 0);
        QVERIFY(find(maps, 50.0001, 9.9950).startsWith("Main Street,"));
        QVERIFY(log->count() > 0);
    }

    /** A region and a larger one that has it */
    void twoPackagesWithTheSamePlace() {
        const auto with_house = [this](const char *number, double lat) {
            const auto index = std::make_shared<MemoryPlaceIndex>();
            index->add({.type = Type::Street, .names = {"Main Street"}, .position = {lat, 10}}).houses = {
                {.number = number, .position = {lat, 10}}};
            return package(index, "0 0 type=town_label label=Null\n");
        };
        const Map a = with_house("9", 50.00008), b = with_house("7", 50);
        QCOMPARE(find({a, b}, 50, 10), "Main Street 7");
        QCOMPARE(find({b, a}, 50, 10), "Main Street 7");
    }

    /** The closest one is the best guess, a district counts like a town */
    void placeOutsideOfAllPackages() {
        const auto index = std::make_shared<MemoryPlaceIndex>();
        index->add({.item = type_town_label_2e5, .names = {"Bigtown"}, .country = "DE", .position = {50.05, 10}});
        index->add(
            {.item = type_district_label,
             .names = {"Suburb"},
             .town = "Bigtown",
             .town_id = index->entries.front().row.id,
             .country = "DE",
             .position = {50.008, 10}});
        const Map north = package(index, "0 0 type=town_label label=Null\n", {{50.005, 9.5}, {50.5, 10.5}});
        const Map other = textMap("10.0 50.0 type=town_label_2e3 label=Village\n");
        QCOMPARE(find({north}, 50.0005, 10), "Suburb, Bigtown, Germany");
        QCOMPARE(find({north, other}, 50.0005, 10), "Village");
        QCOMPARE(find({north, other}, 50.0045, 10), "Suburb, Bigtown, Germany");
    }

    void townsAtABorder() {
        const auto with_town = [this](const char *name, const char *country, double lng, const Square &area) {
            const auto index = std::make_shared<MemoryPlaceIndex>();
            index->add({.item = type_town_label_2e3, .names = {name}, .country = country, .position = {50, lng}});
            return package(index, "0 0 type=town_label label=Null\n", area);
        };
        const Map west = with_town("Westdorf", "DE", 9.98, {{49.5, 9.5}, {50.5, 10}});
        const Map east = with_town("Easton", "AT", 10.012, {{49.5, 10}, {50.5, 10.5}});
        /* within the radius of Easton, but the border is between them */
        QCOMPARE(find({west, east}, 50, 9.9995), "Near Westdorf, Germany");
        QCOMPARE(find({east, west}, 50, 9.9995), "Near Westdorf, Germany");
        QCOMPARE(find({west, east}, 50, 10.0005), "Easton, Austria");
    }

    void twoPackagesAtABorder() {
        /* the river between them is at 10.5 */
        const auto east_index = std::make_shared<MemoryPlaceIndex>();
        east_index->add(
            {.item = type_town_label_2e3, .names = {"Easton"}, .country = "AT", .position = {50.0, 10.503}});
        east_index->add({.type = Type::Street, .names = {"East Road"}, .position = {50.0, 10.502}}).houses = {
            {.number = "1", .position = {50.0, 10.502}}};
        const Map west = package(
            testlandIndex(),
            "type=street_1_city label=\"West Bank\"\n10.4950 49.9000\n10.4950 50.1000\n"
            "type=street_1_city label=\"Bridge (West)\"\n10.4950 50.0100\n10.5010 50.0100\n");
        const Map east = package(
            east_index,
            "type=street_1_city label=\"East Bank\"\n10.5010 49.9000\n10.5010 50.1000\n"
            "type=street_1_city label=\"Bridge (East)\"\n10.4990 50.0100\n10.5010 50.0100\n",
            {{49.5, 10.5}, {50.45, 11.5}});
        for (const std::vector<Map> &maps : {std::vector<Map>{west, east}, std::vector<Map>{east, west}}) {
            QCOMPARE(find(maps, 50.0, 10.502), "East Road 1, Easton, Austria");
            QCOMPARE(find(maps, 50.0, 10.495), "West Bank");
            QCOMPARE(find(maps, 50.0, 10.501), "East Bank, Easton, Austria");
            /* both have the bridge */
            QVERIFY(find(maps, 50.0100, 10.4995).startsWith("Bridge (West)"));
            QVERIFY(find(maps, 50.0100, 10.5005).startsWith("Bridge (East)"));
        }
        /* Easton isn't in this package, and without the other one there is still what this one knows */
        QCOMPARE(find({west}, 50.0, 10.5015), "Near West Bank");
    }

    /** The street and the town are also in the tiles */
    void brokenIndex() {
        const auto index = testlandIndex();
        const Map broken = package(index);
        const Map other = textMap(
            "10.0000 50.0000 type=town_label_2e5 label=Othertown\n"
            "10.0002 50.0002 type=house_number house_number=12 street_name=\"Main St\"\n"
            "type=street_1_city label=\"Main St\"\n9.99 50.0001\n10.01 50.0001\n");
        QCOMPARE(find({broken}, 50.0002, 10.0002), "Main Street 12, 10117 Bigtown, Germany");
        index->is_broken = true;
        QCOMPARE(find({broken}, 50.0002, 10.0002), "Main Street, Bigtown");
        QCOMPARE(find({broken}, 50.2500, 10.0000), "Near Village");
        QCOMPARE(find({broken}, 50.4000, 10.0000), "");
        QCOMPARE(find({broken, other}, 50.0002, 10.0002), "Main St 12, Othertown");
        /* the other one has looked for a number */
        QCOMPARE(find({broken, other}, 50.0001, 9.9950), "Main St, Othertown");
    }
    /** Its file is damaged, or there is no plugin for it */
    void packageWithoutAnIndex() {
        const Map tiles = package(nullptr);
        const Map other = textMap(
            "10.0000 50.0000 type=town_label_2e5 label=Othertown\n"
            "type=street_1_city label=\"Main St\"\n9.99 50.0001\n10.01 50.0001\n");
        QCOMPARE(find({tiles}, 50.0002, 10.0002), "Main Street, Bigtown");
        QCOMPARE(find({tiles}, 50.2500, 10.0000), "Near Village");
        QCOMPARE(find({tiles, other}, 50.0002, 10.0002), "Main St, Othertown");
        QCOMPARE(find({other, tiles}, 50.0150, 10.0002), "Market Walk, Bigtown");
    }
    void indexThatBreaks_data() {
        QTest::addColumn<int>("question");
        QTest::addColumn<QString>("address");
        QTest::newRow("streets") << 1 << "Main Street, Bigtown";
        QTest::newRow("numbers") << 2 << "Main Street, Bigtown";
        QTest::newRow("places") << 3 << "Side Road 2, 10119 Bigtown";
    }
    void indexThatBreaks() {
        QFETCH(const int, question);
        const auto index = testlandIndex();
        int questions = 0;
        index->asked = [&] { index->is_broken = ++questions >= question; };
        QTEST(find({package(index)}, 50.00012, 10.0030), "address");
    }

    void slowIndex() {
        const auto slow = addTestland(std::make_shared<SlowIndex>());
        const Map other = textMap(
            "10.0000 50.0000 type=town_label_2e5 label=Othertown\n"
            "10.0002 50.0002 type=house_number house_number=12 street_name=\"Main St\"\n");
        const auto start = std::chrono::steady_clock::now();
        QCOMPARE(find({package(slow), other}, 50.0002, 10.0002), "Main St 12, Othertown");
        QVERIFY(std::chrono::steady_clock::now() - start < 10s); /* the computer can be busy */
        QCOMPARE(slow->slow_searches, 1);

        /* the closest house is known, but maybe not the city */
        const auto slow_end = addTestland(std::make_shared<SlowIndex>());
        slow_end->fast_questions = 2;
        QCOMPARE(find({package(slow_end)}, 50.0002, 10.0002), "Main Street 12, 10117 Bigtown");
        QCOMPARE(slow_end->slow_searches, 1);

        const auto fast = addTestland(std::make_shared<SlowIndex>());
        fast->fast_questions = 3;
        QCOMPARE(find({package(fast)}, 50.0002, 10.0002), "Main Street 12, 10117 Bigtown, Germany");
        QCOMPARE(fast->slow_searches, 0);
        QCOMPARE(fast->fast_searches, 1);
    }

    /** Before each question to an index and each item of all maps */
    void canceledAtEveryPoint() {
        const auto index = addTestland(std::make_shared<SlowIndex>());
        index->fast_questions = 1'000'000;
        const auto log = std::make_shared<Log>();
        std::atomic<bool> canceled = false;
        int steps = 0, cancel_at = 0;
        const auto step = [&] {
            if (++steps == cancel_at) canceled = true;
        };
        index->asked = log->beforeItem = step;
        const Map other(std::make_shared<RecordingMap>(textMap("10 50 type=town_label label=Other\n"), log), {});
        const std::vector<Map> maps = {TestPackage::of(index, textMap(testland_tiles), testland, log), other};
        const auto find = [&](double lat, double lng) {
            steps = 0;
            canceled = false;
            return find_address(maps, at(lat, lng), projection_mg, &canceled);
        };
        QVERIFY(!find(50.0001, 9.9950).street.isEmpty());
        const int all = steps;
        QVERIFY(all > 10);
        index->fast_searches = 0;
        for (cancel_at = 1; cancel_at <= all; cancel_at++) {
            QCOMPARE(find(50.0001, 9.9950), Address());
            /* at most the question or the item that it was busy with */
            QVERIFY2(steps <= cancel_at + 2, qPrintable(QString("%1 after %2").arg(steps).arg(cancel_at)));
            /* that nobody has waited for the answer says nothing about the disk */
            if (cancel_at <= 3) QCOMPARE(index->fast_searches + index->slow_searches, 0);
        }
    }

    /** The user can switch it off, or there is a newer one */
    void packageIsRemovedWhileItIsAsked() {
        auto index = testlandIndex();
        QSemaphore started, go_on;
        std::atomic<bool> is_first = true;
        index->asked = [&] {
            if (!is_first.exchange(false)) return;
            started.release();
            go_on.acquire();
        };
        const std::weak_ptr<const PlaceIndex> last = index;
        SearchService service;
        QStringList addresses;
        connect(&service, &SearchService::addressFound, this, [&](const Address &address) {
            addresses << address.toString();
        });
        QSignalSpy finished(&service, &SearchService::finished);
        {
            /* the map keeps the only pointer to its index from here on */
            const auto driver = std::make_shared<TestPackage>(
                std::shared_ptr<const PlaceIndex>(index), textMap(testland_tiles), std::make_shared<Log>());
            service.findAddress({Map(driver, {})}, {at(50.0002, 10.0002), projection_mg});
        }
        started.acquire();
        index.reset();
        QVERIFY(!last.expired());
        go_on.release();
        QVERIFY(finished.wait());
        QCOMPARE(addresses, QStringList{"Main Street 12, 10117 Bigtown, Germany"});
        QTRY_VERIFY(last.expired());

        /* and the next address doesn't wait for one that nobody needs any more */
        const auto slow = addTestland(std::make_shared<SlowIndex>());
        service.findAddress({package(slow)}, {at(50.0002, 10.0002), projection_mg});
        service.findAddress({package(testlandIndex())}, {at(50.0001, 9.9950), projection_mg});
        QVERIFY(finished.wait());
        QCOMPARE(addresses.size(), 2);
        QCOMPARE(addresses[1], "Main Street, Bigtown, Germany");
        QCOMPARE(slow->slow_searches, 0);
    }
};

QTEST_GUILESS_MAIN(TestAddress)
#include "testAddress.moc"
