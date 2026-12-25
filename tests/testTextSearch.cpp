/**
 * @file
 * @brief The search for a typed text in the background: SearchService::searchText() and TextSearch
 *
 * The index is one in memory that stops where the test wants it. What the real one does with a slow disk is in
 * testPackageIndex.cpp, and what is found for a text in testPlaceSearch.cpp.
 */

#include <QElapsedTimer>
#include <QLoggingCategory>
#include <QMutex>
#include <QRegularExpression>
#include <QSemaphore>
#include <QSignalSpy>
#include <QTest>
#include <QThread>

#include "core/region_package.h"
#include "core/search_service.h"
#include "core/text_search.h"
#include "memory_map.h"
#include "place_index_fixture.h"

using namespace std::chrono_literals;

namespace {

constexpr GeoCoord harbour{.lat = 10, .lng = -30};

/** @brief An index that counts what happens to it */
class WatchedIndex : public MemoryPlaceIndex {
   public:
    mutable std::atomic<int> opened = 0, read_ahead = 0, listed = 0;
    /** Are called by open(), readAhead() and vocabulary(), and before each find() */
    std::function<void(const SearchStop &)> opening = [](const SearchStop &) {}, reading = opening, listing = opening,
                                            finding = opening;
    mutable std::atomic<int> rated_fast = 0, rated_slow = 0;

    void open(const SearchStop &stop) const override {
        ++opened;
        opening(stop);
    }
    void readAhead(const SearchStop &stop) const override {
        ++read_ahead;
        reading(stop);
    }
    Rows find(const Query &query, const SearchStop &stop) const override {
        finding(stop);
        return MemoryPlaceIndex::find(query, stop);
    }
    bool vocabulary(const std::function<void(QStringView, int)> &found, const SearchStop &stop) const override {
        ++listed;
        listing(stop);
        return MemoryPlaceIndex::vocabulary(found, stop);
    }
    void rate(bool is_fast) const override { ++(is_fast ? rated_fast : rated_slow); }
};

/** @brief A map that only has an index */
class IndexMap : public MapDriver {
   public:
    /** Lives longer than the map */
    struct Closed {
        std::atomic<int> count = 0;
        std::atomic<bool> by_other_thread = false;
    };
    explicit IndexMap(std::shared_ptr<Closed> closed)
        : m_closed(std::move(closed)), m_thread(QThread::currentThread()) {}
    ~IndexMap() override {
        m_closed->by_other_thread = QThread::currentThread() != m_thread;
        ++m_closed->count;
    }

    WatchedIndex index;

    bool supports(MapUse use) const override { return use == MapUse::Search; }
    std::unique_ptr<ItemReader> read(const std::optional<MapSelection> &) const override { return nullptr; }
    /** Is called by placeIndex() */
    std::function<void()> asked = [] {};
    const PlaceIndex *placeIndex() const override {
        asked();
        return &index;
    }

   private:
    std::shared_ptr<Closed> m_closed;
    QThread *m_thread;
};

/** @brief A package with some towns, and what is needed to look into it */
struct Region {
    std::shared_ptr<IndexMap::Closed> closed = std::make_shared<IndexMap::Closed>();
    std::shared_ptr<IndexMap> driver = std::make_shared<IndexMap>(closed);
    std::shared_ptr<RegionPackage> package = std::make_shared<RegionPackage>();

    explicit Region(const QString &name = QStringLiteral("Sampleland"), const QStringList &towns = {"Westport"}) {
        package->region = QStringLiteral("xx-one");
        package->names = {{"en", name}, {"cy", "Gwlad Sampl"}};
        package->languages = {"en", "cy"};
        package->countries = {"GB"};
        double lat = harbour.lat;
        for (const QString &town : towns)
            index().add(
                {.type = PlaceIndex::Type::Place, .tag = "place=town", .names = {town}, .position = {lat += 0.1, -30}});
        index().add(
            {.type = PlaceIndex::Type::Poi, .tag = "amenity=fuel", .names = {"Harbour Fuels"}, .position = harbour});
    }
    WatchedIndex &index() const { return driver->index; }
    Map map() const { return Map(driver, {.type = "package", .path = "somewhere"}, package); }
};

/** @brief Stops a search in the middle until the test lets it go on */
struct Barrier {
    QSemaphore reached, go_on;

    /** Before the next question */
    void addTo(const Region &region) {
        region.index().asked = [this, is_first = std::make_shared<std::atomic<bool>>(true)] {
            if (!is_first->exchange(false)) return;
            reached.release();
            go_on.acquire();
        };
    }
};

QMutex messages_mutex;
QStringList messages;

}  // namespace

class TestTextSearch : public QObject {
    Q_OBJECT

    static TextRequest request(const QString &text) { return {.text = text, .center = harbour, .time_limit = 1h}; }
    static QStringList names(const PlaceResults &results) {
        QStringList ret;
        for (const FoundPlace &place : results.places) ret += place.name;
        return ret;
    }
    static PlaceResults resultOf(const QSignalSpy &spy, qsizetype i = 0) {
        return spy.size() > i ? spy[i][0].value<PlaceResults>() : PlaceResults();
    }
    /** @return Nothing if there isn't exactly one */
    static std::optional<PlaceResults> search(
        SearchService &service, std::vector<Map> maps, const TextRequest &request) {
        QSignalSpy found(&service, &SearchService::placesFound), finished(&service, &SearchService::finished);
        service.searchText(std::move(maps), request);
        if (!finished.wait(10'000) || found.size() != 1) return std::nullopt;
        return resultOf(found);
    }
    static std::optional<PlaceResults> search(std::vector<Map> maps, const QString &text) {
        SearchService service;
        return search(service, std::move(maps), request(text));
    }

   private slots:
    void initTestCase() {
        qputenv("LC_ALL", "C");
        /* the words of the repository */
        qputenv("NAVIT_USER_DATADIR", NAVIT_TEST_CONFIG_DIR "/..");
    }

    void oneResultForEachText() {
        const Region region("Sampleland", {"Westport", "Westport Bay", "Eastport"});
        SearchService service;
        QSignalSpy found(&service, &SearchService::placesFound), finished(&service, &SearchService::finished);
        for (int i = 0; i < 3; i++) {
            const char *text = i == 1 ? "eastport" : "westport";
            service.searchText({region.map()}, request(text));
            QVERIFY(service.isRunning());
            QVERIFY(finished.wait(10'000));
            QVERIFY(!service.isRunning());
            QCOMPARE(found.size(), i + 1);
            QCOMPARE(
                names(resultOf(found, i)),
                i == 1 ? QStringList{"Eastport"} : (QStringList{"Westport", "Westport Bay"}));
            QCOMPARE(resultOf(found, i).searched, QStringList{"Sampleland"});
            QVERIFY(resultOf(found, i).is_complete);
        }
        /* nothing is found, but the user has to hear that */
        const auto nothing = search(service, {region.map()}, request("no such place"));
        QVERIFY(nothing && nothing->places.empty() && nothing->is_complete);
    }

    /** The next letter was typed. Only the last text has results, and nobody waits for the others. */
    void newTextReplacesTheLastOne() {
        const Region region("Sampleland", {"Westport", "Eastport"});
        Barrier barrier;
        barrier.addTo(region);
        SearchService service;
        QSignalSpy found(&service, &SearchService::placesFound), finished(&service, &SearchService::finished);
        service.searchText({region.map()}, request("westport"));
        QVERIFY(barrier.reached.tryAcquire(1, 10'000));
        QElapsedTimer timer;
        timer.start();
        for (const char *text : {"e", "ea", "eas", "eastport"}) service.searchText({region.map()}, request(text));
        service.prepareText({region.map()});
        service.cancel();
        QVERIFY(!service.isRunning());
        service.searchText({region.map()}, request("eastport"));
        QVERIFY2(timer.elapsed() < 1000, qPrintable(QString::number(timer.elapsed())));
        barrier.go_on.release();
        QVERIFY(finished.wait(10'000));
        QCOMPARE(found.size(), 1);
        QCOMPARE(names(resultOf(found)), QStringList{"Eastport"});
        /* the ones between them haven't even begun: this one, and the one that was stopped */
        QCOMPARE(region.index().opened.load(), 2);
        QTest::qWait(50);
        QCOMPARE(found.size(), 1);
        QCOMPARE(finished.size(), 1);
    }

    /** The results are on the way to the user interface when the text changes */
    void newTextAfterTheResults() {
        const Region region("Sampleland", {"Westport", "Eastport"});
        SearchService service;
        QSignalSpy found(&service, &SearchService::placesFound), finished(&service, &SearchService::finished);
        QSemaphore asked;
        region.index().asked = [&] { asked.release(); };
        service.searchText({region.map()}, request("westport"));
        QVERIFY(asked.tryAcquire(1, 10'000));
        QTest::qSleep(100);
        service.searchText({region.map()}, request("eastport"));
        QVERIFY(finished.wait(10'000));
        QCOMPARE(found.size(), 1);
        QCOMPARE(names(resultOf(found)), QStringList{"Eastport"});
    }

    /** The other searches of the service aren't in the way, and end like before */
    void besideTheOtherSearches() {
        const Region region;
        SearchService service;
        QSignalSpy found(&service, &SearchService::placesFound), others(&service, &SearchService::resultsFound),
            address(&service, &SearchService::addressFound), finished(&service, &SearchService::finished);
        service.searchText({region.map()}, request("westport"));
        service.search({}, {SearchLevel::Country, "germany", true});
        QVERIFY(finished.wait(10'000));
        QCOMPARE(others.size(), 1);
        service.findAddress({region.map()}, {{0, 0}, projection_mg});
        QVERIFY(finished.wait(10'000));
        QCOMPARE(address.size(), 1);
        QCOMPARE(found.size(), 0);
        QCOMPARE(
            names(search(service, {region.map()}, request("westport")).value_or(PlaceResults())),
            QStringList{"Westport"});
    }

    /** The user interface doesn't close it: that could take long, and the search still needs it */
    void mapIsRemovedMeanwhile() {
        auto region = std::make_unique<Region>();
        const std::shared_ptr<IndexMap::Closed> closed = region->closed;
        Barrier barrier;
        barrier.addTo(*region);
        SearchService service;
        QSignalSpy found(&service, &SearchService::placesFound), finished(&service, &SearchService::finished);
        service.searchText({region->map()}, request("westport"));
        QVERIFY(barrier.reached.tryAcquire(1, 10'000));
        region.reset();
        QCOMPARE(closed->count.load(), 0);
        /* another build of the same region */
        const Region next("Sampleland", {"New Westport"});
        service.searchText({next.map()}, request("westport"));
        QCOMPARE(closed->count.load(), 0);
        barrier.go_on.release();
        QVERIFY(finished.wait(10'000));
        QCOMPARE(closed->count.load(), 1);
        QVERIFY(closed->by_other_thread);
        QCOMPARE(found.size(), 1);
        QCOMPARE(names(resultOf(found)), QStringList{"New Westport"});
        QCOMPARE(resultOf(found).places[0].ref.map, next.map().id());
    }

    /** A package comes and goes while the other one is searched */
    void otherPackageIsReplaced() {
        const Region stays("Stayland", {"Westport"});
        auto other = std::make_unique<Region>("Goland", QStringList{"Westport Bay"});
        const std::shared_ptr<IndexMap::Closed> closed = other->closed;
        SearchService service;
        QSignalSpy found(&service, &SearchService::placesFound), finished(&service, &SearchService::finished);
        for (int question = 1; question <= 4; question++) {
            /* the search is in the middle of one of the maps when the user removes the other one */
            Barrier barrier;
            const auto count = std::make_shared<std::atomic<int>>(0);
            const Region &busy = question % 2 ? stays : *other;
            busy.index().asked = [&barrier, count] {
                if (++*count != 1) return;
                barrier.reached.release();
                barrier.go_on.acquire();
            };
            service.searchText({stays.map(), other->map()}, request("westport"));
            QVERIFY(barrier.reached.tryAcquire(1, 10'000));
            service.searchText({stays.map()}, request("westport"));
            barrier.go_on.release();
            QVERIFY(finished.wait(10'000));
            QCOMPARE(found.size(), 1);
            QCOMPARE(names(resultOf(found)), QStringList{"Westport"});
            QCOMPARE(resultOf(found).searched, QStringList{"Stayland"});
            busy.index().asked = [] {};
            /* and installs it again */
            found.clear();
            service.searchText({stays.map(), other->map()}, request("westport"));
            QVERIFY(finished.wait(10'000));
            QCOMPARE(names(resultOf(found)), (QStringList{"Westport", "Westport Bay"}));
            QCOMPARE(resultOf(found).searched, (QStringList{"Stayland", "Goland"}));
            found.clear();
        }
        other.reset();
        QTRY_COMPARE(closed->count.load(), 1);
    }

    void endDuringASearch() {
        const Region region;
        Barrier barrier;
        barrier.addTo(region);
        auto service = std::make_unique<SearchService>();
        QSignalSpy found(service.get(), &SearchService::placesFound);
        service->searchText({region.map()}, request("westport"));
        service->searchText({region.map()}, request("westport"));
        QVERIFY(barrier.reached.tryAcquire(1, 10'000));
        barrier.go_on.release();
        QElapsedTimer timer;
        timer.start();
        service.reset();
        QVERIFY2(timer.elapsed() < 1000, qPrintable(QString::number(timer.elapsed())));
        QTest::qWait(20);
        QCOMPARE(found.size(), 0);
        /* the maps of the search are gone with it */
        QCOMPARE(region.driver.use_count(), 1);
    }

    void withOtherMaps() {
        const Region region, broken("Brokenland");
        broken.index().is_broken = true;
        const Map without_index(std::make_shared<MemoryMap>(), {.type = "binfile", .path = "somewhere.bin"});
        const Map without_search(
            std::make_shared<MemoryMap>(), {.type = "package", .path = "somewhere"}, broken.package);

        auto results = search({without_index, region.map(), without_search}, "westport");
        QVERIFY(results);
        QCOMPARE(names(*results), QStringList{"Westport"});
        QCOMPARE(results->searched, QStringList{"Sampleland"});
        QCOMPARE(results->failed, QStringList());

        results = search({broken.map(), region.map()}, "westport");
        QVERIFY(results);
        QCOMPARE(names(*results), QStringList{"Westport"});
        QCOMPARE(results->searched, QStringList{"Sampleland"});
        QCOMPARE(results->failed, QStringList{"Brokenland"});

        /* nothing that could be searched */
        for (const std::vector<Map> &maps : {std::vector<Map>(), {without_index}}) {
            results = search(maps, "westport");
            QVERIFY(results);
            QCOMPARE(*results, PlaceResults());
            results = search(maps, "10.5, -30.25");
            QVERIFY(results);
            QCOMPARE(results->places.size(), 1u);
            QCOMPARE(results->places[0].kind, FoundPlace::Kind::Coordinates);
        }
    }

    /** The numbers of a street, in the same way as the other searches */
    void housesOfAStreet() {
        Region region("Sampleland", {"Westport", "Millford"}), broken("Brokenland");
        const auto add_street = [](const Region &to, const QStringList &houses) {
            PlaceIndex::Row row{
                .type = PlaceIndex::Type::Street, .names = {"High Street"}, .town = "Westport", .town_id = 1};
            row.position = harbour;
            row.has_numbers = true;
            auto &entry = to.index().add(std::move(row));
            entry.towns = {1};
            for (const QString &house : houses) entry.houses.push_back({.number = house, .position = harbour});
        };
        add_street(region, {"10", "2"});
        SearchService service;
        QSignalSpy found(&service, &SearchService::housesFound), finished(&service, &SearchService::finished);
        const auto numbers_of = [&](qsizetype i) {
            QStringList ret;
            for (const auto &house : found.at(i).at(0).value<StreetHouses>().houses) ret += house.number;
            return ret;
        };
        const auto results = search(service, {region.map()}, request("high street"));
        QVERIFY(results && results->places.size() == 1);
        finished.clear();
        const FoundPlace street = results->places[0];
        service.findHouses({region.map(), broken.map()}, {.street = street});
        QVERIFY(finished.wait(10'000));
        QCOMPARE(found.size(), 1);
        QCOMPARE(numbers_of(0), (QStringList{"2", "10"}));
        QVERIFY(found.at(0).at(0).value<StreetHouses>().is_complete);
        found.clear();

        /* the map is replaced while it is searched: only the numbers of the new one arrive */
        Barrier barrier;
        barrier.addTo(region);
        service.findHouses({region.map()}, {.street = street});
        QVERIFY(barrier.reached.tryAcquire(1, 10'000));
        const Region next("Sampleland");
        add_street(next, {"4"});
        service.findHouses({next.map()}, {.street = street});
        barrier.go_on.release();
        QVERIFY(finished.wait(10'000));
        QCOMPARE(found.size(), 1);
        QCOMPARE(numbers_of(0), QStringList{"4"});
        found.clear();

        /* nothing at all after a cancel */
        Barrier other;
        other.addTo(next);
        service.findHouses({next.map()}, {.street = street});
        QVERIFY(other.reached.tryAcquire(1, 10'000));
        service.cancel();
        other.go_on.release();
        QVERIFY(!finished.wait(50));
        QCOMPARE(found.size(), 0);

        /* the disk was too slow for a moment */
        broken.index().is_broken = true;
        service.findHouses({next.map(), broken.map()}, {.street = street});
        QVERIFY(finished.wait(10'000));
        QCOMPARE(numbers_of(0), QStringList{"4"});
        QCOMPARE(found.at(0).at(0).value<StreetHouses>().failed, QStringList{"Brokenland"});
        found.clear();
        std::atomic<int> questions = 0;
        broken.index().asked = [&] {
            if (++questions == 1) broken.index().is_broken = false;
        };
        service.findHouses({next.map(), broken.map()}, {.street = street});
        QVERIFY(finished.wait(10'000));
        QVERIFY(found.at(0).at(0).value<StreetHouses>().is_complete);
    }

    /** The one with the vehicle is asked first, whatever is the order of the maps in the settings */
    void closestMapFirst() {
        const Region regions[] = {
            Region("Farland", {"Port"}), Region("Nearland", {"Port"}), Region("Hereland", {"Port"}),
            Region("Somewhere", {"Port"})};
        for (int i = 0; i < 3; i++) {
            const double east = harbour.lng + 0.5 * (2 - i);
            regions[i].package->area = {
                {{{0, east - 0.2}, {0, east + 0.2}, {20, east + 0.2}, {20, east - 0.2}, {0, east - 0.2}}}};
        }
        const std::vector<Map> maps{regions[0].map(), regions[1].map(), regions[3].map(), regions[2].map()};
        TextSearch search;
        const std::atomic<bool> canceled = false;
        /* the area of the fourth one isn't known, so it can also be there */
        QCOMPARE(
            search.find(maps, request("port"), canceled).searched,
            (QStringList{"Somewhere", "Hereland", "Nearland", "Farland"}));
        TextRequest elsewhere = request("port");
        elsewhere.center.lng += 1;
        QCOMPARE(
            search.find(maps, elsewhere, canceled).searched,
            (QStringList{"Farland", "Somewhere", "Nearland", "Hereland"}));
        /* the words of the languages are only loaded once, wherever the vehicle is */
        const std::shared_ptr<const SearchWords> words = search.words(maps);
        search.find(maps, request("port"), canceled);
        QCOMPARE(search.words(maps), words);
    }

    /** People write it behind an address, but no town in the index has it */
    void namesOfTheRegion() {
        const Region region;
        const SearchWords words = SearchWords::load({"en", "cy"}, {"GB"});
        const QStringList names = names_of_region(*region.package, words);
        QStringList normalised;
        for (const QString &name : names) normalised += normalised_words(name).join(' ');
        for (const char *name :
             {"sampleland", "gwlad sampl", "gb", "gbr", "uk", "united kingdom", "great britain", "y deyrnas unedig"})
            QVERIFY2(normalised.contains(name), name);
        QVERIFY(!names.contains(QString()));
        QCOMPARE(QStringList(names).removeDuplicates(), 0);

        for (const char *text :
             {"westport, sampleland", "westport uk", "westport, Gwlad Sampl, United Kingdom",
              "Westport Great Britain"}) {
            const auto results = search({region.map()}, text);
            QVERIFY2(results && this->names(*results) == QStringList{"Westport"}, text);
            QCOMPARE(results->corrected_text, "");
        }
        RegionPackage unknown;
        unknown.names = {{"en", "Somewhere"}};
        QCOMPARE(names_of_region(unknown, words), QStringList{"Somewhere"});
        unknown.countries = {"ZZ"};
        QCOMPARE(names_of_region(unknown, words), (QStringList{"Somewhere", "ZZ"}));
    }

    /** Many countries have a code with a single letter for their cars. "12 a" is a house, and not number 12 in Austria.
     */
    void letterOfAHouseNumber() {
        for (const auto &[country, number] :
             {std::pair("AT", "12 a"), std::pair("DE", "12 d"), std::pair("FR", "12 f")}) {
            const Region region;
            region.package->countries = {country};
            const QString in_map = QString(number).remove(' ');
            WatchedIndex::Entry &street = region.index().add(
                {.type = PlaceIndex::Type::Street,
                 .names = {"Long Road"},
                 .town = "Westport",
                 .town_id = 1,
                 .context = {"Westport"},
                 .position = harbour,
                 .has_numbers = true});
            street.houses = {{.number = "12", .position = harbour}, {.number = in_map, .position = harbour}};
            for (const char *text : {"long road %1", "westport, long road %1", "long road %1, westport, %2"}) {
                const QString typed = QString(text).replace("%1", number).replace("%2", country);
                const auto results = search({region.map()}, typed);
                QVERIFY2(results && !results->places.empty(), qPrintable(typed));
                QCOMPARE(results->places[0].address.house_number, in_map);
                QCOMPARE(results->corrected_text, QString());
            }
        }
    }

    /** The words are read once, and again for another language */
    void languageChanges() {
        const Region region;
        const auto reset = qScopeGuard([] { qputenv("LC_ALL", "C"); });
        TextSearch text_search;
        const std::vector<Map> maps{region.map()};
        const std::shared_ptr<const SearchWords> english = text_search.words(maps);
        QVERIFY(english->languages.contains("en") && english->languages.contains("cy"));
        QVERIFY(!english->languages.contains("de"));
        QCOMPARE(english->postcodes.size(), 1u);
        QCOMPARE(text_search.words(maps), english);

        SearchService service;
        const auto isPetrolStation = [&](const char *text) {
            const auto results = search(service, maps, request(text));
            return results && results->category && results->category->ids == QStringList{"fuel"};
        };
        QVERIFY(isPetrolStation("petrol station") && !isPetrolStation("tankstelle"));
        qputenv("LC_ALL", "de_AT");
        QVERIFY(isPetrolStation("petrol station") && isPetrolStation("tankstelle"));
        const std::shared_ptr<const SearchWords> german = text_search.words(maps);
        QVERIFY(german != english);
        QCOMPARE(german->first_language, "de");
        qputenv("LC_ALL", "C");
        QVERIFY(!isPetrolStation("tankstelle"));
        /* other maps have other postcodes */
        QVERIFY(text_search.words({})->postcodes.empty());
    }

    /** Navit starts with the maps, and most drives need no search */
    void opensNothingBefore() {
        const Region region;
        SearchService service;
        const std::vector<Map> maps{region.map()};
        QTest::qWait(20);
        QCOMPARE(region.index().opened.load(), 0);
    }

    void prepares() {
        const Region region, other("Farland");
        const Map without_index(std::make_shared<MemoryMap>(), {.type = "binfile", .path = "somewhere.bin"});
        SearchService service;
        QSignalSpy found(&service, &SearchService::placesFound), finished(&service, &SearchService::finished);
        int opened_before_reading = 0;
        region.index().reading = [&](const SearchStop &) { opened_before_reading = other.index().opened; };
        service.prepareText({region.map(), without_index, other.map()});
        QVERIFY(service.isRunning());
        QVERIFY(finished.wait(10'000));
        QCOMPARE(found.size(), 0);
        for (const WatchedIndex *index : {&region.index(), &other.index()}) {
            QCOMPARE(index->opened.load(), 1);
            QCOMPARE(index->read_ahead.load(), 1);
        }
        QCOMPARE(opened_before_reading, 1);
        service.prepareText({});
        QVERIFY(finished.wait(10'000));
    }

    /** The user closes the drawer, or types before everything was read */
    void preparingIsCanceled() {
        const Region region;
        QSemaphore reached;
        std::atomic<int> stopped = 0;
        const auto wait = [&](const SearchStop &stop) {
            reached.release();
            while (!stop.isCanceled()) QThread::msleep(1);
            ++stopped;
        };
        SearchService service;
        QSignalSpy found(&service, &SearchService::placesFound), finished(&service, &SearchService::finished);
        region.index().reading = wait;
        service.prepareText({region.map()});
        QVERIFY(reached.tryAcquire(1, 10'000));
        service.cancel();
        QTRY_COMPARE(stopped.load(), 1);
        service.prepareText({region.map()});
        QVERIFY(reached.tryAcquire(1, 10'000));
        service.searchText({region.map()}, request("westport"));
        QVERIFY(finished.wait(10'000));
        QCOMPARE(stopped.load(), 2);
        QCOMPARE(finished.size(), 1);
        QCOMPARE(names(resultOf(found)), QStringList{"Westport"});

        /* also while the file is opened */
        const Region slow;
        slow.index().opening = wait;
        {
            SearchService other;
            other.prepareText({slow.map()});
            QVERIFY(reached.tryAcquire(1, 10'000));
        }
        QCOMPARE(stopped.load(), 3);
        QCOMPARE(slow.index().read_ahead.load(), 0);
    }

    /** They are read before the user makes the first error, and only once */
    void wordsForErrors() {
        const Region region, other("Farland", {"Farport"});
        const std::vector<Map> maps{region.map(), other.map()};
        SearchService service;
        QSignalSpy finished(&service, &SearchService::finished);
        service.prepareText(maps);
        QVERIFY(finished.wait(10'000));
        QTRY_COMPARE(region.index().listed.load() + other.index().listed.load(), 2);
        for (const char *text : {"wesport", "westprot", "farpotr"}) {
            const auto results = search(service, maps, request(text));
            QVERIFY(results && results->is_complete);
            const QString expected = text[0] == 'w' ? "Westport" : "Farport";
            QCOMPARE(names(*results), QStringList{expected});
            QCOMPARE(results->corrected_text, expected.toLower());
            QVERIFY(!results->leaves_words_out);
        }
        QCOMPARE(region.index().listed.load(), 1);
        QCOMPARE(other.index().listed.load(), 1);

        /* nothing was prepared, and then without an error */
        const Region later;
        QCOMPARE(names(search(service, {later.map()}, request("westport")).value_or(PlaceResults())).size(), 1);
        QCOMPARE(later.index().listed.load(), 0);
        QCOMPARE(names(search(service, {later.map()}, request("wesport")).value_or(PlaceResults())).size(), 1);
        QCOMPARE(later.index().listed.load(), 1);
    }

    /** What was read isn't lost when the user types on, and the search with an error waits for the end */
    void wordsAreStillRead() {
        const Region region("Sampleland", {"Westport", "Eastport"});
        QSemaphore reached, go_on;
        region.index().listing = [&](const SearchStop &) {
            reached.release();
            go_on.acquire();
        };
        SearchService service;
        QSignalSpy found(&service, &SearchService::placesFound), finished(&service, &SearchService::finished);
        service.prepareText({region.map()});
        QVERIFY(reached.tryAcquire(1, 10'000));
        /* a text without an error doesn't wait */
        QCOMPARE(
            names(search(service, {region.map()}, request("westport")).value_or(PlaceResults())),
            QStringList{"Westport"});
        found.clear();
        finished.clear();
        for (const char *text : {"wesport", "wespor", "eastprot"}) {
            service.searchText({region.map()}, request(text));
            QTest::qWait(20);
        }
        QCOMPARE(found.size(), 0);
        QVERIFY(service.isRunning());
        go_on.release();
        QVERIFY(finished.wait(10'000));
        QCOMPARE(found.size(), 1);
        QCOMPARE(names(resultOf(found)), QStringList{"Eastport"});
        QCOMPARE(resultOf(found).corrected_text, "eastport");
        QCOMPARE(region.index().listed.load(), 1);
    }

    /** The user closes the search: everything stops, and the memory is free */
    void wordsAreReleased() {
        const Region region;
        QSemaphore reached;
        std::atomic<int> stopped = 0;
        const auto wait = [&](const SearchStop &stop) {
            reached.release();
            while (!stop.isDue()) QThread::msleep(1);
            ++stopped;
        };
        region.index().listing = wait;
        SearchService service;
        QSignalSpy found(&service, &SearchService::placesFound), finished(&service, &SearchService::finished);
        /* nothing to do */
        service.releaseText();
        service.searchText({region.map()}, request("wesport"));
        QVERIFY(reached.tryAcquire(1, 10'000));
        QElapsedTimer timer;
        timer.start();
        service.releaseText();
        QVERIFY2(timer.elapsed() < 1000, qPrintable(QString::number(timer.elapsed())));
        QVERIFY(!service.isRunning());
        QTRY_COMPARE(stopped.load(), 1);
        QTest::qWait(50);
        QCOMPARE(found.size(), 0);
        QCOMPARE(finished.size(), 0);
        /* neither the lists nor the search have the map any more */
        QTRY_COMPARE(region.driver.use_count(), 1);
        QCOMPARE(region.index().listed.load(), 1);

        /* the next time they are read again */
        region.index().listing = [](const SearchStop &) {};
        for (int i = 2; i < 4; i++) {
            QCOMPARE(
                names(search(service, {region.map()}, request("wesport")).value_or(PlaceResults())),
                QStringList{"Westport"});
            QCOMPARE(region.index().listed.load(), i);
            service.releaseText();
        }

        /* the end of the program */
        const Region last;
        last.index().listing = wait;
        {
            SearchService other;
            other.prepareText({last.map()});
            QVERIFY(reached.tryAcquire(1, 10'000));
        }
        QCOMPARE(stopped.load(), 2);
        QCOMPARE(last.driver.use_count(), 1);
    }

    /** Each package needs up to 1 MB for them, so nothing may stay when the search is closed */
    void wordsOfAllMapsAreReleased() {
        const Region regions[] = {
            Region("One", {"Westport"}), Region("Two", {"Eastport"}), Region("Three", {"Northport"})};
        std::vector<Map> maps;
        for (const Region &region : regions) maps.push_back(region.map());
        SearchService service;
        QSignalSpy finished(&service, &SearchService::finished);
        for (int round = 1; round <= 2; round++) {
            service.prepareText(maps);
            QVERIFY(finished.wait(10'000));
            for (const char *text : {"wesport", "easport", "nortport"})
                QCOMPARE(search(service, maps, request(text)).value_or(PlaceResults()).places.size(), 1u);
            for (const Region &region : regions) QTRY_COMPARE(region.index().listed.load(), round);
            service.releaseText();
        }
        maps.clear();
        for (const Region &region : regions) QTRY_COMPARE(region.driver.use_count(), 1);
    }

    /** The user closes the search in the last moment of the preparation, then nothing must be read again */
    void releasedWhilePreparing() {
        const Region region;
        TextSearch search;
        std::atomic<bool> canceled = false;
        int calls = 0;
        QThread *thread = QThread::currentThread();
        /* the one that reads the list asks as well */
        region.driver->asked = [&] { calls += QThread::currentThread() == thread; };
        search.prepare(std::vector{region.map()}, canceled);
        QTRY_COMPARE(region.index().listed.load(), 1);
        search.release();
        const int last = calls;
        QVERIFY(last > 0);
        /* the last call is just before the list is read, but nothing may depend on that */
        for (int i = 1; i <= last; i++) {
            canceled = false;
            calls = 0;
            region.driver->asked = [&] {
                if (++calls != i) return;
                canceled = true;
                search.release();
            };
            search.prepare(std::vector{region.map()}, canceled);
        }
        region.driver->asked = [] {};
        QTest::qWait(50);
        QCOMPARE(region.index().listed.load(), 1);
        QTRY_COMPARE(region.driver.use_count(), 1);
    }

    /** One map needs too long for its words. The others don't lose theirs, whatever the order is. */
    void slowWordsBesideOthers() {
        const Region slow("Slowland", {"Eastport"}), fast("Fastland", {"Westport"});
        slow.index().listing = [](const SearchStop &stop) {
            while (!stop.isDue()) QThread::msleep(1);
        };
        VocabularyStore store;
        std::atomic<bool> canceled = false;
        const SearchStop stop(&canceled);
        QVERIFY(store.get(fast.map(), stop));
        store.prepare(slow.map(), stop);
        QVERIFY(!store.get(slow.map(), stop.within(20ms)));
        /* there is no time left */
        QVERIFY(store.get(fast.map(), stop.within(0ms)));
        canceled = true;
        QVERIFY(!store.get(fast.map(), stop));
        QCOMPARE(fast.index().listed.load(), 1);

        SearchService service;
        const auto results = search(service, {slow.map(), fast.map()}, request("wetsport"));
        QVERIFY(results);
        QCOMPARE(names(*results), QStringList{"Westport"});
        QCOMPARE(results->corrected_text, "westport");
        QVERIFY(!results->is_complete);
    }

    /** Each map has its own words, also another build of the same region */
    void wordsOfAnotherMap() {
        auto region = std::make_unique<Region>();
        const std::shared_ptr<IndexMap::Closed> closed = region->closed;
        QSemaphore reached;
        region->index().listing = [&](const SearchStop &stop) {
            reached.release();
            while (!stop.isDue()) QThread::msleep(1);
        };
        SearchService service;
        QSignalSpy finished(&service, &SearchService::finished);
        service.prepareText({region->map()});
        QVERIFY(reached.tryAcquire(1, 10'000));
        region.reset();
        const Region next("Sampleland", {"Eastport"});
        const auto results = search(service, {next.map()}, request("eastprot"));
        QVERIFY(results && results->is_complete);
        QCOMPARE(results->corrected_text, "eastport");
        /* the list that nobody needs was stopped, and its thread has closed the map */
        QTRY_COMPARE(closed->count.load(), 1);
        QVERIFY(closed->by_other_thread);
    }

    /** The user is told that something can be missing, but doesn't have to wait each time */
    void wordsCannotBeRead() {
        const Region broken, slow;
        broken.index().listing = [&](const SearchStop &) { broken.index().is_broken = true; };
        SearchService service;
        QSemaphore end;
        slow.index().listing = [&](const SearchStop &) { end.acquire(); };
        for (const Region *region : {&broken, &slow}) {
            for (int i = 0; i < 2; i++) {
                QElapsedTimer timer;
                timer.start();
                const auto results = search(service, {region->map()}, request("wesport"));
                QVERIFY(results && results->places.empty() && !results->is_complete);
                QCOMPARE(results->corrected_text, QString());
                QVERIFY2(timer.elapsed() < 9'000, qPrintable(QString::number(timer.elapsed())));
                QCOMPARE(region->index().listed.load(), 1);
                broken.index().is_broken = false;
            }
        }
        end.release();
        QTRY_COMPARE(
            names(search(service, {slow.map()}, request("wesport")).value_or(PlaceResults())), QStringList{"Westport"});
        QCOMPARE(slow.index().listed.load(), 1);
    }

    /** Opening a map can take as long as it needs, the time of the search begins afterwards. */
    void hasATimeLimit() {
        const Region region;
        SearchService service;
        TextRequest some = request("westport somewhere else");
        for (const auto limit : {20ms, 200ms, 2'000ms}) {
            some.time_limit = limit;
            region.index().opening = [&](const SearchStop &) { QThread::sleep(limit * 2); };
            const auto results = search(service, {region.map()}, some);
            QVERIFY(results);
            if (results->is_complete) break;
            /* on a busy computer the first time can be too short */
            QVERIFY(limit < 2'000ms);
        }
        region.index().opening = [](const SearchStop &) {};
        some.time_limit = 20ms;
        region.index().asked = [] { QThread::msleep(25); };
        const auto results = search(service, {region.map()}, some);
        QVERIFY(results && !results->is_complete);
        QCOMPARE(results->searched, QStringList{"Sampleland"});
    }

    /** One package is on a card that is broken, or somebody has made it to be slow. The others are still searched, and
     * the user is told that something may be missing. */
    void slowMapBesideAnother() {
        const Region slow("Slowland"), good("Goodland", {"Westport", "Eastport"});
        const auto wait = [](const SearchStop &stop) {
            while (!stop.isDue()) QThread::msleep(1);
        };
        slow.index().finding = wait;
        SearchService service;
        TextRequest some = request("westport");
        some.time_limit = 1s;
        const auto isAnswered = [&](const std::vector<Map> &maps) {
            const auto results = search(service, maps, some);
            return results && names(*results) == QStringList{"Westport"} && !results->is_complete &&
                   results->searched == QStringList{"Goodland"} && results->failed == QStringList{"Slowland"};
        };
        QElapsedTimer timer;
        timer.start();
        QVERIFY(isAnswered({slow.map(), good.map()}));
        QVERIFY2(timer.elapsed() < 950, qPrintable(QString::number(timer.elapsed())));
        QVERIFY(isAnswered({good.map(), slow.map()}));
        QCOMPARE(slow.index().rated_slow.load(), 2);
        QCOMPARE(slow.index().rated_fast.load(), 0);
        QCOMPARE(good.index().rated_slow.load(), 0);
        QCOMPARE(good.index().rated_fast.load(), 2);
        /* two of them aren't too many either */
        const Region other("Slowland");
        other.index().finding = wait;
        auto results = search(service, {slow.map(), other.map(), good.map()}, some);
        QVERIFY(results && !results->is_complete);
        QCOMPARE(names(*results), QStringList{"Westport"});
        QCOMPARE(results->searched, QStringList{"Goodland"});
        QCOMPARE(results->failed.size(), 2);

        /* without others it can use all of the time. A search that the user has stopped says nothing about the map. */
        slow.index().rated_slow = 0;
        some.time_limit = 100ms;
        results = search(service, {slow.map()}, some);
        QVERIFY(results && !results->is_complete);
        QCOMPARE(slow.index().rated_slow.load(), 1);
        some.time_limit = 1h;
        QSemaphore reached;
        slow.index().finding = [&](const SearchStop &stop) {
            reached.release();
            wait(stop);
        };
        service.searchText({slow.map(), good.map()}, some);
        QVERIFY(reached.tryAcquire(1, 10'000));
        QVERIFY(search(service, {good.map()}, some));
        QCOMPARE(slow.index().rated_slow.load(), 1);
        QCOMPARE(slow.index().rated_fast.load(), 0);
    }

    /** "The map doesn't have this number" would be wrong if there was no time to read them */
    void houseNumbersOfASlowMap() {
        const Region slow("Slowland"), good("Goodland");
        for (const Region *region : {&slow, &good}) {
            region->index()
                .add(
                    {.type = PlaceIndex::Type::Street,
                     .names = {region->package->names["en"] + " Road"},
                     .position = harbour,
                     .has_numbers = true})
                .houses = {{.number = "1", .position = harbour}};
        }
        int questions = 0;
        /* the first one is for the street */
        slow.index().asked = [&] {
            if (++questions == 2) QThread::msleep(700);
        };
        TextRequest some = request("slowland road 5");
        some.time_limit = 1s;
        SearchService service;
        auto results = search(service, {slow.map(), good.map()}, some);
        QVERIFY(results && !results->places.empty());
        QCOMPARE(results->places[0].name, "Slowland Road");
        QCOMPARE(results->places[0].missing_number, QString());
        QVERIFY(!results->is_complete);
        some.text = "goodland road 5";
        results = search(service, {good.map()}, some);
        QVERIFY(results && !results->places.empty());
        QCOMPARE(results->places[0].missing_number, "5");
    }

    /** The disk was too slow, and works again since the second question. Without another try something would be missing
     * without a sign. */
    void indexRecovers() {
        const Region region, other("Farland", {"Farport"});
        region.index().is_broken = true;
        int questions = 0;
        region.index().asked = [&] {
            if (++questions == 2) region.index().is_broken = false;
        };
        const auto results = search({other.map(), region.map()}, "westport");
        QVERIFY(results);
        QCOMPARE(names(*results), QStringList{"Westport"});
        QCOMPARE(results->searched, (QStringList{"Farland", "Sampleland"}));
        QCOMPARE(results->failed, QStringList());
    }

    /** It can be where somebody lives */
    void textIsNotInTheLog() {
        messages.clear();
        QLoggingCategory::setFilterRules("*.debug=true");
        const QtMessageHandler before =
            qInstallMessageHandler([](QtMsgType, const QMessageLogContext &, const QString &message) {
                const QMutexLocker lock(&messages_mutex);
                messages += message;
            });
        const Region region, broken("Brokenland");
        broken.index().is_broken = true;
        for (const char *text :
             {"secret", "3 secret street, westport", "geo:51.5,secret", "petrol near secret", "\"secret*",
              "wesport secret", "wesport"})
            search({region.map(), broken.map()}, text);
        qInstallMessageHandler(before);
        QLoggingCategory::setFilterRules(QString());
        QVERIFY2(
            messages.filter(QRegularExpression("secret|we.*port", QRegularExpression::CaseInsensitiveOption)).isEmpty(),
            qPrintable(messages.join('\n')));
    }

    /** Somebody types quickly while the maps are replaced. For ThreadSanitizer, see docs/development/building.rst. */
    void typesWhileMapsAreReplaced() {
        SearchService service;
        QStringList expected;
        MapId map = MapId::None;
        int found = 0, wrong = 0;
        bool is_answered = true;
        connect(&service, &SearchService::placesFound, this, [&](const PlaceResults &results) {
            ++found;
            /* also if there is a second answer, or one after cancel() */
            wrong += is_answered || names(results) != expected || results.places[0].ref.map != map;
            is_answered = true;
        });
        auto region = std::make_unique<Region>();
        std::vector<std::shared_ptr<IndexMap::Closed>> closed;
        /* each text has another result than the one before */
        const QStringList towns{"Westport", "Eastport", "Northport"};
        const auto type = [&](int i) {
            const QString &town = towns[i % towns.size()];
            const Map current = region->map();
            expected = {town};
            map = current.id();
            is_answered = false;
            /* "wetsport" */
            const bool has_error = i % 4 == 1;
            QString text = town.toLower().first(has_error ? town.size() : 3 + i % 6);
            if (has_error) std::swap(text[2], text[3]);
            service.searchText({current}, request(text));
        };
        for (int i = 0; i < 400; i++) {
            if (i % 7 == 0) {
                closed.push_back(region->closed);
                region = std::make_unique<Region>("Sampleland", towns);
            }
            switch (i % 11) {
                case 3:
                    is_answered = true;
                    service.prepareText({region->map()});
                    break;
                case 6:
                    is_answered = true;
                    service.cancel();
                    break;
                case 9:
                    is_answered = true;
                    service.releaseText();
                    break;
                default:
                    type(i);
            }
            /* so that they are in all possible states when the next one comes */
            QTest::qWait(i % 5 == 0 ? 3 : 0);
            if (i % 9 == 0) QTRY_VERIFY(!service.isRunning());
        }
        QSignalSpy finished(&service, &SearchService::finished);
        type(0);
        QVERIFY(finished.wait(10'000));
        QVERIFY(found > 0);
        QVERIFY(is_answered);
        QCOMPARE(wrong, 0);
        for (const auto &one : closed) QTRY_COMPARE(one->count.load(), 1);
        qInfo("%d searches had results", found);
    }
};

QTEST_GUILESS_MAIN(TestTextSearch)
#include "testTextSearch.moc"
