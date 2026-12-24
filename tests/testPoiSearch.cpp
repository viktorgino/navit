#include <algorithm>
#include <memory>
#include <ranges>
#include <thread>

#include <QFile>
#include <QSemaphore>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include "core/map_search.h"
#include "core/place_texts.h"
#include "core/search_service.h"
#include "core/search_words.h"
#include "indexed_package.h"
#include "map_fixture.h"

using namespace std::chrono_literals;

namespace {

const std::vector<std::pair<GeoCoord, GeoCoord>> square = {{{50, 10}, {51, 11}}};

PoiRequest near(double lat, double lng, const char *type = "poi_fuel") {
    PoiRequest ret{.center = {*from_geo(projection_mg, {lat, lng}), projection_mg}, .distance = 5000};
    if (*type) ret.type = ItemType::fromName(type);
    return ret;
}

struct Found {
    std::vector<PoiResult> pois;
    PoiSummary summary;

    QStringList names() const {
        QStringList ret;
        for (const PoiResult &poi : pois) ret << poi.name;
        return ret;
    }
};
Found search(const std::vector<Map> &maps, const PoiRequest &request) {
    Found ret;
    ret.summary = search_pois(
        MapCollection(maps), request, [&](PoiResult poi) { ret.pois.push_back(std::move(poi)); }, [] { return true; });
    return ret;
}

std::shared_ptr<MemoryPlaceIndex> petrolStations() {
    auto ret = std::make_shared<MemoryPlaceIndex>();
    const auto add = [&](PlaceIndex::Row row) {
        row.type = PlaceIndex::Type::Poi;
        if (row.tag.isEmpty()) row.tag = "amenity=fuel";
        row.item = ItemType::fromName(row.tag == "amenity=fuel" ? "poi_fuel" : "");
        ret->add(std::move(row));
    };
    add({.names = {"Far\nStation"}, .position = {50.52, 10.5}});
    add(
        {.names = {"Tesco", "Tesco Extra"},
         .brand = "Esso",
         .street = "High Street",
         .house_number = "5",
         .district = "Splott",
         .town = "Cardiff",
         .country = "GB",
         .postcode = "CF10 1AA",
         .position = {50.501, 10.5}});
    add(
        {.brand = "Shell",
         .operated_by = "Smith",
         .street = "Low Road",
         .town = "Cardiff",
         .position = {50.502, 10.5}});
    add({.operated_by = "Smith", .position = {50.503, 10.5}});
    add({.position = {50.504, 10.5}});
    add({.tag = "amenity=dentist", .names = {"Dr. Dent"}, .position = {50.505, 10.5}});
    return ret;
}

}  // namespace

/** Where the lists of places nearby come from: from a package or from the other maps, see also testSearch.cpp */
class TestPoiSearch : public QObject {
    Q_OBJECT

    QTemporaryDir m_dir;

    Map textMap(const char *name, const char *content) const {
        QFile file(m_dir.filePath(name));
        if (!file.open(QIODevice::WriteOnly) || file.write(content) < 0) return {};
        file.close();
        return MapFixture::open("textfile", file.fileName());
    }
    /** Has a bank and two petrol stations near the ones of the package */
    Map otherMap() const {
        return textMap(
            "other",
            "10.5000 50.5005 type=poi_fuel label=\"Other Station\"\n"
            "10.5000 50.5010 type=poi_fuel\n"
            "10.5000 50.5007 type=poi_bank label=Bank\n"
            "12.0000 50.5000 type=poi_fuel label=\"Outside\"\n");
    }

   private slots:
    void initTestCase() {
        QVERIFY(MapFixture::init());
        qputenv("NAVIT_SHAREDIR", NAVIT_TEST_CONFIG_DIR "/..");
    }
    void init() { QTest::failOnWarning(); }

    /** Every button for a kind of place finds something in packages, and in the other maps */
    void buttonsHaveTagsAndTypes() {
        const SearchWords words = SearchWords::load({});
        QStringList ids;
        for (const SearchCategory &category : words.categories | std::views::take(10)) {
            ids << category.id;
            QVERIFY2(!category.tags.isEmpty() && !category.items.empty(), qPrintable(category.id));
            QVERIFY2(!category_title(category.id).isEmpty(), qPrintable(category.id));
        }
        /* the first ones are beside home and work on a small screen */
        QCOMPARE(ids.first(4), (QStringList{"fuel", "charging", "parking", "food"}));
        QVERIFY(ids.contains("hospital"));
        /* not the ones of the places to eat, which have more types */
        QCOMPARE(words.tagsOf(ItemType::fromName("poi_restaurant")), QStringList{"amenity=restaurant"});
        QCOMPARE(words.tagsOf(ItemType::fromName("poi_hotel")), (QStringList{"tourism=hotel", "tourism=motel"}));
        QCOMPARE(words.tagsOf(ItemType::fromName("poi_zoo")), QStringList());
    }

    /** There is no button for what no map has. A map that can't tell it counts as if it had everything. */
    void findsTheKindsOfTheMaps() {
        const std::atomic<bool> go_on = false, canceled = true;
        const Map package = IndexedPackage::of(petrolStations(), square);
        QCOMPARE(find_categories({}, 10, go_on), QStringList());
        QCOMPARE(find_categories({package}, 10, go_on), QStringList{"fuel"});
        /* it isn't one of the first ones */
        QCOMPARE(find_categories({package}, 100, go_on), (QStringList{"fuel", "dentist"}));
        QCOMPARE(find_categories({otherMap()}, 10, go_on).size(), 10);
        QCOMPARE(find_categories({package, otherMap()}, 10, go_on).size(), 10);
        QVERIFY(!find_categories({otherMap()}, 100, go_on).contains("dentist"));
        QCOMPARE(find_categories({package}, 10, canceled), QStringList());

        SearchService service;
        QSignalSpy found(&service, &SearchService::categoriesFound);
        service.findCategories({package}, 10);
        QTRY_COMPARE(found.size(), 1);
        QCOMPARE(found[0][0].toStringList(), QStringList{"fuel"});
    }

    void showsWhatThePackageHas() {
        const Map map = IndexedPackage::of(petrolStations(), square);
        const Found found = search({otherMap(), map}, near(50.5, 10.5));
        QCOMPARE(found.names(), (QStringList{"Tesco", "Shell", "Smith", "", "Far Station"}));
        QVERIFY(std::ranges::is_sorted(found.pois, {}, &PoiResult::distance));
        QCOMPARE(found.pois[0].distance, 111);
        QCOMPARE(found.pois[0].address.toString(), "High Street 5, Splott, CF10 1AA Cardiff, United Kingdom");
        /* without a number it is a guess */
        QCOMPARE(found.pois[1].address.toString(), "Near Low Road, Cardiff");
        QCOMPARE(found.pois[2].address.toString(), "");
        for (const PoiResult &poi : found.pois) {
            QCOMPARE(poi.tag, "amenity=fuel");
            QVERIFY(poi.type == ItemType::fromName("poi_fuel"));
            QCOMPARE(poi.ref.map, map.id());
            QVERIFY(poi.ref.row > 0);
        }
        QCOMPARE(found.summary.distance, 50'000);
        QVERIFY(!found.summary.has_more);
        QCOMPARE(found.summary.failed, "");
    }

    /** Only what has a name, like in the other maps */
    void showsAllKindsOfPlaces() {
        const Found found = search({IndexedPackage::of(petrolStations(), square)}, near(50.5, 10.5, ""));
        QCOMPARE(found.names(), (QStringList{"Tesco", "Shell", "Smith", "Dr. Dent", "Far Station"}));
        QVERIFY(found.pois[3].type == type_none);

        /* a page is full, no matter how many have no name */
        auto index = std::make_shared<MemoryPlaceIndex>();
        for (int i = 0; i < 300; i++) {
            index->add(
                {.type = PlaceIndex::Type::Poi,
                 .tag = "amenity=parking",
                 .names = i % 30 ? QStringList() : QStringList{QString::number(i)},
                 .position = {50.5 + 0.0001 * i, 10.5}});
        }
        PoiRequest request = near(50.5, 10.5, "");
        request.index_limit = 4;
        const Found page = search({IndexedPackage::of(index, square)}, request);
        QCOMPARE(page.names(), (QStringList{"0", "30", "60", "90"}));
        QVERIFY(page.summary.has_more);
        request.index_limit = 50;
        QCOMPARE(search({IndexedPackage::of(index, square)}, request).pois.size(), 10);
    }

    /** The first page, and then what comes after it */
    void hasPages() {
        const Map map = IndexedPackage::of(petrolStations(), square);
        PoiRequest request = near(50.5, 10.5);
        request.index_limit = 2;
        Found found = search({map}, request);
        QCOMPARE(found.names(), (QStringList{"Tesco", "Shell"}));
        QVERIFY(found.summary.has_more);
        request.index_limit = 5;
        request.more_of = map.id();
        found = search({otherMap(), map}, request);
        QCOMPARE(found.pois.size(), 5);
        QVERIFY(!found.summary.has_more);
        /* the package was removed */
        found = search({otherMap()}, request);
        QCOMPARE(found.pois.size(), 0);
        QVERIFY(!found.summary.has_more);
        request.index_limit = 0;
        QCOMPARE(search({map}, request).pois.size(), 0);

        auto many = std::make_shared<MemoryPlaceIndex>();
        for (int i = 0; i < 1100; i++) {
            many->add({.type = PlaceIndex::Type::Poi, .tag = "amenity=fuel", .position = {50.5 + 0.0001 * i, 10.5}});
        }
        request = near(50.5, 10.5);
        QCOMPARE(search({IndexedPackage::of(many, square)}, request).pois.size(), 50);
        request.index_limit = 5000;
        found = search({IndexedPackage::of(many, square)}, request);
        QCOMPARE(found.pois.size(), 1000);
        QVERIFY(!found.summary.has_more);
        /* and not further away than this */
        request.index_distance = 1000;
        QCOMPARE(search({IndexedPackage::of(many, square)}, request).pois.size(), 90);
    }

    void usesOtherMapsOutsideOfThePackage() {
        const Map map = IndexedPackage::of(petrolStations(), square);
        /* close to the ones in the package, but this place isn't in it */
        const Map elsewhere = IndexedPackage::of(petrolStations(), {{{52, 10}, {53, 11}}});
        QCOMPARE(search({elsewhere, otherMap()}, near(50.5, 10.5)).names(), QStringList{"Other Station"});
        const Found found = search({map, otherMap()}, near(50.5, 12));
        QCOMPARE(found.names(), QStringList{"Outside"});
        QCOMPARE(found.summary.distance, 5000);
        QCOMPARE(found.summary.failed, "");
        QVERIFY(!found.pois[0].ref);
    }

    void otherMapsAloneAreAsBefore() {
        const Found found = search({otherMap()}, near(50.5, 10.5, ""));
        QCOMPARE(found.names(), (QStringList{"Other Station", "Bank"})); /* one has no name */
        QCOMPARE(found.pois[0].distance, 55);
        QCOMPARE(found.pois[0].tag, "");
        QVERIFY(!found.pois[0].ref && !found.summary.has_more && found.summary.failed.isEmpty());
        QCOMPARE(search({otherMap()}, near(50.5, 10.5)).names(), QStringList{"Other Station"});
        QCOMPARE(search({}, near(50.5, 10.5)).pois.size(), 0);
    }

    void kindThatIsNotInThePackage() {
        const Map map = IndexedPackage::of(petrolStations(), square);
        /* there is one source, also if it has nothing */
        const Found found = search({map, otherMap()}, near(50.5, 10.5, "poi_hotel"));
        QCOMPARE(found.pois.size(), 0);
        QVERIFY(!found.summary.has_more && found.summary.failed.isEmpty());
        QCOMPARE(found.summary.distance, 50'000);
        /* nobody has told which tags this is */
        const Map zoo = textMap("zoo", "10.5000 50.5005 type=poi_zoo label=Zoo\n");
        QCOMPARE(search({map, zoo}, near(50.5, 10.5, "poi_zoo")).names(), QStringList{"Zoo"});
    }

    /** What somebody has typed can mean several kinds of places */
    void findsSeveralKinds() {
        const Map map = IndexedPackage::of(petrolStations(), square);
        PoiRequest request = near(50.5, 10.5, "");
        request.categories = {"fuel", "dentist"};
        const Found found = search({map, otherMap()}, request);
        QCOMPARE(found.names(), (QStringList{"Tesco", "Shell", "Smith", "", "Dr. Dent", "Far Station"}));
        QCOMPARE(found.pois[4].tag, "amenity=dentist");
        request.categories = {"dentist"};
        QCOMPARE(search({map, otherMap()}, request).names(), QStringList{"Dr. Dent"});
        /* the order of the car parks is the same as for the button */
        auto car_parks = std::make_shared<MemoryPlaceIndex>();
        for (const char *name : {"", "Castle"}) {
            car_parks->add(
                {.type = PlaceIndex::Type::Poi,
                 .tag = "amenity=parking",
                 .names = *name ? QStringList{name} : QStringList(),
                 .position = {*name ? 50.503 : 50.501, 10.5}});
        }
        request.categories = {"parking"};
        const Map parking = IndexedPackage::of(car_parks, square);
        QCOMPARE(search({parking}, request).names(), (QStringList{"Castle", ""}));

        /* the other maps have types, but not for every kind */
        request.categories = {"dentist", "fuel", "bank"};
        QCOMPARE(search({otherMap()}, request).names(), (QStringList{"Other Station", "Bank"}));
        request.categories = {"dentist"};
        const Found none = search({otherMap()}, request);
        QCOMPARE(none.pois.size(), 0);
        QVERIFY(none.summary.has_map);
        /* the file with the categories is another one now */
        request.categories = {"igloo"};
        QCOMPARE(search({map, otherMap()}, request).pois.size(), 0);
    }

    /** The search for a text finds the places of a package also from outside. The list behind it can't be empty. */
    void findsKindsOnTheOtherSideOfTheBorder() {
        const Map map = IndexedPackage::of(petrolStations(), square);
        PoiRequest request = near(50.5, 9.9, "");
        request.categories = {"fuel"};
        request.index_limit = 2;
        Found found = search({map}, request);
        QCOMPARE(found.pois.size(), 2);
        QVERIFY(found.summary.has_map && found.summary.has_more);
        request.index_limit = 50;
        request.more_of = map.id();
        found = search({map}, request);
        QCOMPARE(found.pois.size(), 5);
        QVERIFY(!found.summary.has_more);
        /* The results are only from the package, so this map can't replace them. It has a single one of its kind. */
        request = near(50.5, 9.9, "");
        request.categories = {"fuel"};
        const Map here =
            textMap("here", "9.9000 50.5005 type=poi_fuel label=Here\n9.9000 50.5005 type=poi_bank label=Bank\n");
        QCOMPARE(search({map, here}, request).pois.size(), 5);
        QCOMPARE(search({map, here}, request).names(), search({map}, request).names());
        request.categories = {"bank"};
        QCOMPARE(search({map, here}, request).names(), QStringList{"Bank"});
        request.categories = {"fuel"};
        /* the package of the place itself can't be read */
        const auto broken = petrolStations();
        broken->is_broken = true;
        const Map damaged = IndexedPackage::of(broken, {{{50, 9}, {51, 10}}}, "Westland");
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("can't be read from the package"));
        found = search({damaged, map, here}, request);
        QCOMPARE(found.pois.size(), 5);
        QCOMPARE(found.summary.failed, "Westland");
        /* it isn't there for the buttons, they only have maps of the place */
        QVERIFY(!search({map}, near(50.5, 9.9)).summary.has_map);
        /* too far away */
        request = near(50.5, 9, "");
        request.categories = {"fuel"};
        found = search({map}, request);
        QCOMPARE(found.pois.size(), 0);
        QVERIFY(!found.summary.has_map);
    }

    void takesTheFirstPackageThatWorks() {
        auto other = std::make_shared<MemoryPlaceIndex>();
        other->add(
            {.type = PlaceIndex::Type::Poi, .tag = "amenity=fuel", .names = {"Second"}, .position = {50.5, 10.5}});
        const auto first = petrolStations();
        const std::vector<Map> maps = {
            IndexedPackage::of(first, square), IndexedPackage::of(other, square, "Otherland"), otherMap()};
        QCOMPARE(search(maps, near(50.5, 10.5)).names().first(), "Tesco");
        first->is_broken = true;
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("can't be read from the package Testland"));
        QCOMPARE(search(maps, near(50.5, 10.5)).names(), QStringList{"Second"});
    }

    void usesOtherMapsIfThePackageIsBroken() {
        const auto index = petrolStations();
        index->is_broken = true;
        const Map map = IndexedPackage::of(index, square);
        const QRegularExpression message("can't be read from the package Testland");
        QTest::ignoreMessage(QtWarningMsg, message);
        QCOMPARE(search({map, otherMap()}, near(50.5, 10.5)).names(), QStringList{"Other Station"});
        /* the user has to know why there is nothing */
        QTest::ignoreMessage(QtWarningMsg, message);
        const Found found = search({map}, near(50.5, 10.5));
        QCOMPARE(found.pois.size(), 0);
        QCOMPARE(found.summary.failed, "Testland");
        QVERIFY(!found.summary.has_more);
        /* not the other maps in the same list */
        PoiRequest more = near(50.5, 10.5);
        more.more_of = map.id();
        QTest::ignoreMessage(QtWarningMsg, message);
        const Found page = search({map, otherMap()}, more);
        QCOMPARE(page.pois.size(), 0);
        /* the user can ask again */
        QVERIFY(page.summary.has_more);
    }

    /** "Nothing found" would be wrong then */
    void tellsIfThereIsNoMapOfThePlace() {
        const Map map = IndexedPackage::of(petrolStations(), square);
        for (const std::vector<Map> &maps : {std::vector<Map>(), {map}, {otherMap()}, {map, otherMap()}}) {
            const PoiSummary summary = search(maps, near(40, 10)).summary;
            QVERIFY(!summary.has_map);
            QCOMPARE(summary.failed, "");
        }
        /* only the kind is missing */
        QVERIFY(search({map}, near(50.5, 10.5, "poi_hotel")).summary.has_map);
        QVERIFY(search({otherMap()}, near(50.5, 10.5, "poi_hotel")).summary.has_map);
        QVERIFY(search({map}, near(50.5, 10.5)).summary.has_map);
        /* its area is known, but not what is there */
        const Found found = search({IndexedPackage::of(nullptr, square)}, near(50.5, 10.5));
        QCOMPARE(found.summary.failed, "Testland");
    }

    /** What the package knows about them is used, but a place that nobody has described is shown */
    void leavesOutClosedPlaces() {
        auto index = std::make_shared<MemoryPlaceIndex>();
        const QStringList hours{"closed", "Off", "24/7 closed", "Mo-Su off", "24/7", "Mo-Fr 08:00-18:00; Sa,Su off",
                                ""};
        for (qsizetype i = 0; i < hours.size(); i++) {
            auto &entry = index->add(
                {.type = PlaceIndex::Type::Poi,
                 .tag = "amenity=fuel",
                 .names = {QString::number(i)},
                 .position = {50.5 + 0.001 * i, 10.5}});
            if (!hours[i].isEmpty()) entry.details.push_back({.key = "opening_hours", .value = hours[i]});
        }
        for (const char *type : {"poi_fuel", ""})
            QCOMPARE(
                search({IndexedPackage::of(index, square)}, near(50.5, 10.5, type)).names(),
                (QStringList{"4", "5", "6"}));
    }

    /** Most car parks have no name, the driver would only see six times "Car Park" */
    void putsPublicCarParksFirst() {
        auto index = std::make_shared<MemoryPlaceIndex>();
        const auto add = [&](int meters, const char *name, std::vector<PlaceIndex::Detail> details = {}) {
            index
                ->add(
                    {.type = PlaceIndex::Type::Poi,
                     .tag = "amenity=parking",
                     .names = *name ? QStringList{name} : QStringList(),
                     .position = {50.5 + meters / 111195., 10.5}})
                .details = std::move(details);
        };
        add(20, "");
        add(100, "Hotel", {{.key = "access", .value = "customers"}, {.key = "fee", .value = "yes"}});
        add(200, "Station");
        add(300, "", {{.key = "fee", .value = "no"}});
        add(350, "", {{.key = "access", .value = "unknown"}});
        add(400, "", {{.key = "access", .value = "yes"}});
        add(600, "");
        add(1010, "Far");
        const Map map = IndexedPackage::of(index, square);
        const auto distances = [](const Found &found) {
            QList<int> ret;
            for (const PoiResult &poi : found.pois) ret << (poi.distance + 5) / 10 * 10;
            return ret;
        };
        PoiRequest request = near(50.5, 10.5, "poi_car_parking");
        QCOMPARE(distances(search({map}, request)), (QList<int>{200, 300, 400, 20, 100, 350, 600, 1010}));
        /* a page still has the closest ones */
        request.index_limit = 3;
        QCOMPARE(distances(search({map}, request)), (QList<int>{200, 20, 100}));
        /* not in a list where all have a name */
        QCOMPARE(distances(search({map}, near(50.5, 10.5, ""))), (QList<int>{100, 200, 1010}));
    }

    void doesNotWaitForASlowDisk() {
        const auto index = petrolStations();
        index->asked = [] { std::this_thread::sleep_for(30ms); };
        PoiRequest request = near(50.5, 10.5);
        const Map map = IndexedPackage::of(index, square);
        QCOMPARE(search({map, otherMap()}, request).names().first(), "Tesco");
        request.index_time = 10ms;
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("can't be read from the package"));
        QCOMPARE(search({map, otherMap()}, request).names(), QStringList{"Other Station"});
    }

    /** The button for all places asks again if too many have no name. What the first question has found isn't lost. */
    void keepsWhatWasFoundInTime() {
        auto index = std::make_shared<MemoryPlaceIndex>();
        for (int i = 0; i < 300; i++) {
            index->add(
                {.type = PlaceIndex::Type::Poi,
                 .tag = "amenity=pub",
                 .names = i % 2 ? QStringList{QString::number(i)} : QStringList(),
                 .position = {50.5 + 0.0001 * i, 10.5}});
        }
        int questions = 0;
        index->asked = [&] {
            if (++questions == 2) std::this_thread::sleep_for(600ms);
        };
        PoiRequest request = near(50.5, 10.5, "");
        request.index_time = 500ms;
        const Map map = IndexedPackage::of(index, square);
        const Found found = search({map}, request);
        QCOMPARE(questions, 2);
        QCOMPARE(found.pois.size(), 25);
        QCOMPARE(found.pois.back().name, "49");
        QCOMPARE(found.summary.failed, "");
        QVERIFY(found.summary.has_more);
        QCOMPARE(search({map}, request).pois.size(), 50);
    }

    void overTheDateLine() {
        auto index = std::make_shared<MemoryPlaceIndex>();
        index->add({.type = PlaceIndex::Type::Poi, .tag = "amenity=fuel", .names = {"East"}, .position = {0, -179.99}});
        index->add({.type = PlaceIndex::Type::Poi, .tag = "amenity=fuel", .names = {"West"}, .position = {0, 179.97}});
        const Map map = IndexedPackage::of(index, {{{-1, 179}, {1, 180}}, {{-1, -180}, {1, -179}}});
        const Found found = search({map}, near(0, 179.99));
        QCOMPARE(found.names(), (QStringList{"East", "West"}));
        QCOMPARE(found.pois[0].distance, 2223);
        const GeoCoord east = to_geo(projection_mg, found.pois[0].position.point);
        QVERIFY(std::abs(east.lng + 179.99) < 1e-4);
        QCOMPARE(search({map}, near(0, -179.98)).names(), (QStringList{"East", "West"}));
    }

    void serviceTellsWhatItHasFound() {
        const auto index = petrolStations();
        const MapCollection maps({IndexedPackage::of(index, square), otherMap()});
        SearchService service;
        QStringList names, order;
        connect(&service, &SearchService::poisFound, this, [&](const QList<PoiResult> &pois) {
            order << "found";
            for (const PoiResult &poi : pois) names << poi.name;
        });
        connect(&service, &SearchService::poisComplete, this, [&](const PoiSummary &summary) {
            order << QString("complete %1").arg(summary.has_more);
        });
        QSignalSpy finished(&service, &SearchService::finished);
        PoiRequest request = near(50.5, 10.5);
        request.index_limit = 3;
        service.searchPois(maps, request);
        QVERIFY(finished.wait());
        QCOMPARE(names, (QStringList{"Tesco", "Shell", "Smith"}));
        QCOMPARE(order, (QStringList{"found", "complete 1"}));

        /* also if there is nothing */
        order.clear();
        service.searchPois({}, request);
        QVERIFY(finished.wait());
        QCOMPARE(order, QStringList{"complete 0"});

        /* canceled while the index is asked: no result, no other maps and no warning */
        QSemaphore started, go_on;
        index->asked = [&] {
            started.release();
            go_on.acquire();
        };
        order.clear();
        service.searchPois(maps, request);
        started.acquire();
        service.cancel();
        go_on.release();
        service.searchPois({}, request);
        QVERIFY(finished.wait());
        QCOMPARE(order, QStringList{"complete 0"});
    }
};

QTEST_GUILESS_MAIN(TestPoiSearch)
#include "testPoiSearch.moc"
