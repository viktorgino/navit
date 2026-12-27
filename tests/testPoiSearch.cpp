#include <algorithm>
#include <memory>
#include <ranges>
#include <thread>

#include <QFile>
#include <QSemaphore>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include "core/clock.h"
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
        QCOMPARE(found.summary.failed, QStringList());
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
        request.more_of = found.summary.maps;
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
        const Map elsewhere = IndexedPackage::of(petrolStations(), {{{52, 10}, {53, 11}}});
        QCOMPARE(search({elsewhere, otherMap()}, near(50.5, 10.5)).names(), QStringList{"Other Station"});
        const Found found = search({map, otherMap()}, near(50.5, 12));
        QCOMPARE(found.names(), QStringList{"Outside"});
        QCOMPARE(found.summary.distance, 5000);
        QCOMPARE(found.summary.failed, QStringList());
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

    /** Somebody who needs fuel now has no use for a closed station. For a dinner tomorrow it doesn't matter. */
    void closedPlacesComeLast() {
        const auto index = std::make_shared<MemoryPlaceIndex>();
        const auto add = [&](const char *name, const char *tag, double lat, const char *hours) {
            index->add({.type = PlaceIndex::Type::Poi, .tag = tag, .names = {name}, .position = {lat, 10.5}}).details =
                *hours ? std::vector<PlaceIndex::Detail>{{.poi = 0, .key = "hours", .value = hours}}
                       : std::vector<PlaceIndex::Detail>();
        };
        for (const char *tag : {"amenity=fuel", "amenity=restaurant", "amenity=parking"}) {
            add("Closed", tag, 50.501, "0101-1231:");
            add("Day", tag, 50.502, "540-1080,1980-2520,3420-3960,4860-5400,6300-6840,7740-8280,9180-9720");
            add("Unknown", tag, 50.503, "");
            add("Always", tag, 50.504, "0-10080");
        }
        const Map map = IndexedPackage::of(index, square);
        const auto namesAt = [&](const char *time, const char *category) {
            Clock::set(QDateTime::fromString(time, Qt::ISODate));
            PoiRequest request = near(50.5, 10.5, "");
            request.categories = {category};
            const Found found = search({map}, request);
            Clock::set({});
            return found.names();
        };
        const char *noon = "2026-11-18T12:00:00Z", *night = "2026-11-18T23:00:00Z", *wrong = "1970-01-01T12:00:00Z";
        QCOMPARE(namesAt(noon, "fuel"), (QStringList{"Day", "Unknown", "Always", "Closed"}));
        QCOMPARE(namesAt(night, "fuel"), (QStringList{"Unknown", "Always", "Closed", "Day"}));
        QCOMPARE(namesAt(night, "parking"), (QStringList{"Unknown", "Always", "Closed", "Day"}));
        QCOMPARE(namesAt(wrong, "fuel"), (QStringList{"Closed", "Day", "Unknown", "Always"}));
        QCOMPARE(namesAt(night, "food"), (QStringList{"Closed", "Day", "Unknown", "Always"}));

        PoiRequest request = near(50.5, 10.5, "");
        request.categories = {"food"};
        const Found found = search({map}, request);
        QVERIFY(found.pois[1].hours.hours.isKnown() && !found.pois[2].hours.hours.isKnown());
        QCOMPARE(found.pois[1].hours.timezone, "Europe/London");
        QCOMPARE(found.pois[1].hours.build, 2026010101);
    }

    /** The search for a text finds the places of a package also from outside. The list behind it can't have less. */
    void findsKindsOnTheOtherSideOfTheBorder() {
        const Map map = IndexedPackage::of(petrolStations(), square);
        PoiRequest request = near(50.5, 9.9, "");
        request.categories = {"fuel"};
        request.index_limit = 2;
        Found found = search({map}, request);
        QCOMPARE(found.pois.size(), 2);
        QVERIFY(found.summary.has_map && found.summary.has_more);
        request.index_limit = 50;
        request.more_of = found.summary.maps;
        found = search({map}, request);
        QCOMPARE(found.pois.size(), 5);
        QVERIFY(!found.summary.has_more);
        /* the other map only has what is on this side */
        request = near(50.5, 9.9, "");
        request.categories = {"fuel"};
        const Map here =
            textMap("here", "9.9000 50.5005 type=poi_fuel label=Here\n9.9000 50.5005 type=poi_bank label=Bank\n");
        const QStringList from_package = search({map}, request).names();
        QCOMPARE(from_package.size(), 5);
        QCOMPARE(search({map, here}, request).names(), QStringList{"Here"} + from_package);
        request.categories = {"bank"};
        QCOMPARE(search({map, here}, request).names(), QStringList{"Bank"});
        request.categories = {"fuel"};
        /* the package of the place itself can't be read */
        const auto broken = petrolStations();
        broken->is_broken = true;
        const Map damaged = IndexedPackage::of(broken, {{{50, 9}, {51, 10}}}, "Westland");
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("can't be read from the package"));
        found = search({damaged, map, here}, request);
        QCOMPARE(found.names(), QStringList{"Here"} + from_package);
        QCOMPARE(found.summary.failed, QStringList{"Westland"});
        /* it is the same for the buttons */
        found = search({map}, near(50.5, 9.9));
        QCOMPARE(found.names(), from_package);
        QVERIFY(found.summary.has_map);
        /* too far away */
        request = near(50.5, 9, "");
        request.categories = {"fuel"};
        found = search({map}, request);
        QCOMPARE(found.pois.size(), 0);
        QVERIFY(!found.summary.has_map);
    }

    /** Two packages at a border and another map that has everything, but knows less about it. In kilometers. */
    static GeoCoord at(double east, double north = 0) {
        return {.lat = 50.5 + north / 111.195, .lng = 10 + east / 70.73};
    }
    static PoiRequest nearBorder(double east, const QStringList &categories = {"fuel"}) {
        const GeoCoord center = at(east);
        PoiRequest ret = near(center.lat, center.lng, "");
        ret.categories = categories;
        return ret;
    }
    static void add(
        MemoryPlaceIndex &index, int osm, const QString &name, GeoCoord position,
        std::vector<PlaceIndex::Detail> details = {}, const QString &tag = QStringLiteral("amenity=fuel")) {
        index
            .add(
                {.type = PlaceIndex::Type::Poi,
                 .item = ItemType::fromName("poi_fuel"),
                 .tag = tag,
                 .names = name.isEmpty() ? QStringList() : QStringList{name},
                 .position = position,
                 .osm = osm})
            .details = std::move(details);
    }
    static Map packageBetween(std::shared_ptr<PlaceIndex> index, double west, double east, const char *name) {
        return IndexedPackage::of(std::move(index), {{at(west, -100), at(east, 100)}}, name);
    }

    /** The list goes on behind the border of a package, with each place only once */
    void mergesPackages() {
        const auto west = std::make_shared<MemoryPlaceIndex>(), east = std::make_shared<MemoryPlaceIndex>();
        for (int i = 1; i <= 60; i++) {
            add(*west, 10 * i, QStringLiteral("West %1").arg(i), at(-0.5 * i));
            add(*east, 10 * i + 1, QStringLiteral("East %1").arg(i), at(0.5 * i + 0.1));
        }
        /* what is close to the border is in both, and the better one has the place in its area */
        add(*west, 5, "Border", at(0.05), {{.key = "opening_hours", .value = "closed"}});
        add(*east, 5, "Border East", at(0.05));
        add(*east, 7, "Closed", at(-0.05), {{.key = "opening_hours", .value = "closed"}});
        add(*west, 7, "Border West", at(-0.05));
        const Map west_map = packageBetween(west, -100, 0, "West"), east_map = packageBetween(east, 0, 100, "East");
        for (const std::vector<Map> &maps : {std::vector{west_map, east_map}, {east_map, west_map}}) {
            PoiRequest request = nearBorder(0.2);
            Found found = search(maps, request);
            QCOMPARE(found.names().first(5), (QStringList{"Border East", "Border West", "East 1", "West 1", "East 2"}));
            QCOMPARE(found.pois.size(), 50);
            QVERIFY(std::ranges::is_sorted(found.pois, {}, &PoiResult::distance));
            QVERIFY(found.summary.has_more && found.summary.has_map);
            QCOMPARE(found.summary.maps, (std::vector{east_map.id(), west_map.id()}));
            QCOMPARE(found.summary.distance, 50'000);
            /* each page has the last one at its beginning, until there is nothing more */
            QStringList last = found.names();
            for (const int count : {100, 122}) {
                request.index_limit += 50;
                request.more_of = found.summary.maps;
                found = search(maps, request);
                QCOMPARE(found.pois.size(), count);
                QCOMPARE(found.names().first(last.size()), last);
                last = found.names();
                QCOMPARE(found.summary.has_more, count == 100);
            }
            last.removeDuplicates();
            QCOMPARE(last.size(), 122);
            /* from outside of both: the closest one of them comes first */
            found = search(maps, nearBorder(-110));
            QCOMPARE(found.pois.size(), 0);
            QVERIFY(!found.summary.has_map);
        }

        /* one of them is gone: no page without its places */
        PoiRequest request = nearBorder(0.2);
        request.more_of = {east_map.id(), west_map.id()};
        request.index_limit = 100;
        Found found = search({east_map}, request);
        QVERIFY(found.pois.empty() && !found.summary.has_more);
        const QRegularExpression message("can't be read from the package West");
        /* it is only slow at the moment */
        request.index_time = 1000ms;
        west->asked = [] { std::this_thread::sleep_for(1100ms); };
        QTest::ignoreMessage(QtWarningMsg, message);
        found = search({east_map, west_map}, request);
        QVERIFY(found.pois.empty() && found.summary.has_more);
        QCOMPARE(found.summary.maps, request.more_of);
        west->asked = [] {};
        request.index_time = 3000ms;
        /* It can't be read any more: the others go on, but not with another map in its area. That one would have again
         * what is already in the list. */
        west->is_broken = true;
        const Map other = textMap("everywhere", "9.9900 50.5000 type=poi_fuel label=\"West 1\"\n");
        QVERIFY(other);
        for (int page = 0; page < 2; page++) {
            QTest::ignoreMessage(QtWarningMsg, message);
            found = search({east_map, west_map, other}, request);
            QCOMPARE(found.pois.size(), 61);
            QCOMPARE(found.names().first(3), (QStringList{"Border East", "East 1", "East 2"}));
            QVERIFY(!found.summary.has_more);
            QCOMPARE(found.summary.failed, QStringList{"West"});
            QCOMPARE(found.summary.maps, request.more_of);
            request.more_of = found.summary.maps;
        }
        /* a new list has what the other one knows */
        request.more_of.clear();
        QTest::ignoreMessage(QtWarningMsg, message);
        found = search({west_map, east_map}, request);
        QCOMPARE(found.names().first(3), (QStringList{"Border East", "East 1", "East 2"}));
        QCOMPARE(found.summary.failed, QStringList{"West"});
        QCOMPARE(found.summary.maps, std::vector{east_map.id()});
    }

    /** The steps of the car parks go over the border */
    void mergesCarParks() {
        const auto west = std::make_shared<MemoryPlaceIndex>(), east = std::make_shared<MemoryPlaceIndex>();
        const auto addTo = [](MemoryPlaceIndex &index, int osm, const char *name, double position) {
            add(index, osm, name, at(position), {}, "amenity=parking");
        };
        addTo(*west, 1, "", -0.1);
        addTo(*west, 2, "West", -0.4);
        addTo(*east, 3, "", 0.2);
        addTo(*east, 4, "East", 0.3);
        addTo(*east, 5, "Far", 0.6);
        const std::vector<Map> maps{packageBetween(west, -100, 0, "West"), packageBetween(east, 0, 100, "East")};
        const Found found = search(maps, nearBorder(0, {"parking"}));
        QCOMPARE(found.names(), (QStringList{"East", "West", "", "", "Far"}));
        QCOMPARE(found.pois[2].distance / 10, 9);
    }

    /** Behind the border of the only package there can be another map. It also has what is in the package. */
    void mergesOtherMaps() {
        const auto west = std::make_shared<MemoryPlaceIndex>();
        add(*west, 1, "Near", at(-3));
        add(*west, 2, "Middle", at(-6));
        add(*west, 3, "Over the Border", at(0.05));
        const Map package = packageBetween(west, -100, 0, "West");
        const auto line = [](const char *name, double east) {
            return QStringLiteral("%1 %2 type=poi_fuel label=\"%3\"\n")
                .arg(at(east).lng, 0, 'f', 6)
                .arg(at(east).lat, 0, 'f', 6)
                .arg(QLatin1StringView(name));
        };
        const QString content = line("Near", -3) + line("Middle", -6) + line("Only in the other map", -5) +
                                line("Over the border", 0.055) + line("East 1", 1) + line("East 2", 4);
        const Map other = textMap("border", content.toUtf8().constData());
        QVERIFY(other);
        PoiRequest request = nearBorder(-2);
        Found found = search({package, other}, request);
        QCOMPARE(found.names(), (QStringList{"Near", "Over the Border", "East 1", "Middle"}));
        QVERIFY(found.pois[0].ref && !found.pois[2].ref);
        QCOMPARE(found.summary.distance, 5000); /* the shorter one of both */
        QVERIFY(!found.summary.has_more);
        /* from the other side */
        found = search({package, other}, nearBorder(2));
        QCOMPARE(found.names(), (QStringList{"East 1", "Over the Border", "East 2", "Near", "Middle"}));
        QVERIFY(found.summary.has_map);
        /* far away from the border nobody needs the other map */
        found = search({package, other}, nearBorder(-6));
        QCOMPARE(found.names(), (QStringList{"Middle", "Near", "Over the Border"}));
        QCOMPARE(found.summary.distance, 50'000);
        /* two packages without a hole between them don't need it either */
        const auto east = std::make_shared<MemoryPlaceIndex>();
        add(*east, 4, "East", at(1));
        found = search({package, packageBetween(east, 0, 100, "East"), other}, nearBorder(-2));
        QCOMPARE(found.names(), (QStringList{"Near", "Over the Border", "East", "Middle"}));
        QCOMPARE(found.summary.distance, 50'000);

        /* pages: the next one has no place of the other map again */
        request.index_limit = 3;
        found = search({package, other}, request);
        QCOMPARE(found.names(), (QStringList{"Near", "Over the Border", "East 1"}));
        QVERIFY(found.summary.has_more);
        request.more_of = found.summary.maps;
        request.known = {found.pois[2].position.point};
        request.index_limit = 6;
        found = search({package, other}, request);
        QCOMPARE(found.names(), (QStringList{"Near", "Over the Border", "Middle"}));
        QVERIFY(!found.summary.has_more);
        /* without the package the other map has everything */
        west->is_broken = true;
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("can't be read from the package"));
        request = nearBorder(-2);
        found = search({package, other}, request);
        QCOMPARE(found.names(), (QStringList{"Near", "Over the border", "Only in the other map", "East 1", "Middle"}));
        QCOMPARE(found.summary.failed, QStringList{"West"});
    }

    /** What is closer than the border doesn't wait for the other maps, they can be slow */
    void showsThePackageBeforeOtherMaps() {
        const auto west = std::make_shared<MemoryPlaceIndex>();
        add(*west, 1, "Near", at(-3));
        add(*west, 2, "Far", at(-10));
        const Map package = packageBetween(west, -100, 0, "West");
        const Map other = textMap("behind", "10.0100 50.5000 type=poi_fuel label=East\n");
        QStringList found;
        qsizetype before = -1;
        const auto progress = [&] {
            if (before < 0) before = found.size();
            return true;
        };
        search_pois(
            MapCollection({package, other}), nearBorder(-4), [&](const PoiResult &poi) { found += poi.name; },
            progress);
        QCOMPARE(found, (QStringList{"Near", "East", "Far"}));
        QCOMPARE(before, 1);
        /* they aren't read at all while the package has enough */
        PoiRequest first_page = nearBorder(-4);
        first_page.index_limit = 1;
        Found page = search({package, other}, first_page);
        QCOMPARE(page.names(), QStringList{"Near"});
        QVERIFY(page.summary.has_more);
        first_page.index_limit = 3;
        first_page.more_of = page.summary.maps;
        page = search({package, other}, first_page);
        QCOMPARE(page.names(), (QStringList{"Near", "East", "Far"}));
        QVERIFY(!page.summary.has_more);
        /* canceled at each point */
        for (int last = 1; last < 5; last++) {
            int count = 0;
            found.clear();
            search_pois(
                MapCollection({package, other}), nearBorder(-4), [&](const PoiResult &poi) { found += poi.name; },
                [&] { return ++count < last; });
            QVERIFY2(
                found == (last < 4 ? QStringList{"Near"} : QStringList{"Near", "East", "Far"}),
                qPrintable(found.join(u',')));
        }
    }

    /** One of the packages is on a slow disk: the other one still has its turn */
    void slowPackageBesideAnother() {
        const auto west = std::make_shared<MemoryPlaceIndex>(), east = std::make_shared<MemoryPlaceIndex>();
        add(*west, 1, "West", at(-1));
        add(*east, 2, "East", at(1));
        west->asked = [] { std::this_thread::sleep_for(600ms); };
        const std::vector<Map> maps{packageBetween(west, -100, 0, "West"), packageBetween(east, 0, 100, "East")};
        PoiRequest request = nearBorder(-0.5);
        request.index_time = 1000ms;
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("can't be read from the package West"));
        const Found found = search(maps, request);
        QCOMPARE(found.names(), QStringList{"East"});
        QCOMPARE(found.summary.failed, QStringList{"West"});
    }

    void usesOnlyPackagesThatWork() {
        auto other = std::make_shared<MemoryPlaceIndex>();
        other->add(
            {.type = PlaceIndex::Type::Poi, .tag = "amenity=fuel", .names = {"Second"}, .position = {50.5, 10.5}});
        const auto first = petrolStations();
        const std::vector<Map> maps = {
            IndexedPackage::of(first, square), IndexedPackage::of(other, square, "Otherland"), otherMap()};
        QCOMPARE(search(maps, near(50.5, 10.5)).names().first(2), (QStringList{"Second", "Tesco"}));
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
        QCOMPARE(found.summary.failed, QStringList{"Testland"});
        QVERIFY(!found.summary.has_more);
        /* not the other maps in the same list */
        PoiRequest more = near(50.5, 10.5);
        more.more_of = {map.id()};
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
            QCOMPARE(summary.failed, QStringList());
        }
        /* only the kind is missing */
        QVERIFY(search({map}, near(50.5, 10.5, "poi_hotel")).summary.has_map);
        QVERIFY(search({otherMap()}, near(50.5, 10.5, "poi_hotel")).summary.has_map);
        QVERIFY(search({map}, near(50.5, 10.5)).summary.has_map);
        /* its area is known, but not what is there */
        const Found found = search({IndexedPackage::of(nullptr, square)}, near(50.5, 10.5));
        QCOMPARE(found.summary.failed, QStringList{"Testland"});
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
        QCOMPARE(found.summary.failed, QStringList());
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
