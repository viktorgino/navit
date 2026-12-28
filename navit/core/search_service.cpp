#include "core/search_service.h"

#include <variant>

#include <QElapsedTimer>

#include "core/text_search.h"

/** In ms, the first results are shown right away */
static constexpr int batch_interval = 50;

SearchService::SearchService(QObject *parent) : QObject(parent), m_text_search(std::make_shared<TextSearch>()) {
    /* a map driver remembers the last town, and a search should wait until the one before has stopped */
    m_pool.setMaxThreadCount(1);
}

SearchService::~SearchService() {
    cancel();
    m_pool.waitForDone();
}

void SearchService::cancel() {
    if (m_canceled) *m_canceled = true;
    m_canceled.reset();
}

/**
 * @param search Runs on the other thread. Its parameters are a function for each result, one that is called regularly
 * and tells whether to go on, and the variable that is set when the search is canceled.
 * @param found Is called with a list of results, on the thread of this object
 */
template <class Result, class Search, class Found>
void SearchService::start(Search search, Found found) {
    cancel();
    m_canceled = std::make_shared<std::atomic<bool>>(false);
    m_pool.start([this, found, search = std::move(search), canceled = m_canceled] {
        /* runs on the other thread, where only the queue of this object may be used */
        const auto post = [&](auto function) {
            QMetaObject::invokeMethod(
                this,
                [canceled, function = std::move(function)] {
                    if (!*canceled) function();
                },
                Qt::QueuedConnection);
        };
        QList<Result> results;
        QElapsedTimer last;
        const auto flush = [&] {
            if (results.isEmpty()) return;
            post([found, batch = std::exchange(results, {})] { found(batch); });
            last.start();
        };
        const auto progress = [&] {
            if (!last.isValid() || last.elapsed() >= batch_interval) flush();
            return !*canceled;
        };
        if (!progress()) return;
        search([&](Result result) { results << std::move(result); }, progress, *canceled);
        flush();
        post([this] {
            m_canceled.reset();
            emit finished();
        });
    });
}

void SearchService::search(std::vector<Map> maps, SearchRequest request) {
    /* the summary is the last one */
    using Result = std::variant<SearchResult, StepSummary>;
    start<Result>(
        [search = m_text_search, maps = std::move(maps), request = std::move(request)](
            const std::function<void(Result)> &found, const SearchProgress &progress,
            const std::atomic<bool> &canceled) { found(search->findStep(maps, request, found, progress, canceled)); },
        [this](const QList<Result> &results) {
            QList<SearchResult> places;
            for (const Result &result : results) {
                if (const auto *place = std::get_if<SearchResult>(&result)) places << *place;
            }
            if (!places.isEmpty()) emit resultsFound(places);
            if (const auto *summary = std::get_if<StepSummary>(&results.last())) emit stepComplete(*summary);
        });
}

void SearchService::searchPois(MapCollection maps, PoiRequest request) {
    /* the summary is the last one */
    using Result = std::variant<PoiResult, PoiSummary>;
    start<Result>(
        [maps = std::move(maps), request = std::move(request)](
            const std::function<void(Result)> &found, const SearchProgress &progress,
            const std::atomic<bool> &canceled) { found(search_pois(maps, request, found, progress, &canceled)); },
        [this](const QList<Result> &results) {
            QList<PoiResult> pois;
            for (const Result &result : results) {
                if (const auto *poi = std::get_if<PoiResult>(&result)) pois << *poi;
            }
            if (!pois.isEmpty()) emit poisFound(pois);
            if (const auto *summary = std::get_if<PoiSummary>(&results.last())) emit poisComplete(*summary);
        });
}

void SearchService::searchAlong(MapCollection maps, AlongRequest request, RoutePlan plan) {
    using Detour = std::pair<int, StopDetour>;
    using Result = std::variant<AlongResults, Detour>;
    start<Result>(
        [maps = std::move(maps), request = std::move(request), plan = std::move(plan)](
            const std::function<void(Result)> &found, const SearchProgress &progress,
            const std::atomic<bool> &canceled) {
            const RouteCorridor corridor(plan.route, plan.progress);
            const AlongResults results = find_along_route(maps, request, corridor, plan.request.departure, &canceled);
            found(results);
            const SearchStop stop = SearchStop(&canceled).within(max_detour_time);
            for (std::size_t i = 0; i < results.places.size() && progress() && !stop.isDue(); i++) {
                const PlaceAlong &place = results.places[i];
                if (const auto detour = calculate_detour(plan, corridor, place.point, place.spot, &canceled))
                    found(Detour(static_cast<int>(i), *detour));
            }
        },
        [this](const QList<Result> &results) {
            for (const Result &result : results) {
                if (const auto *places = std::get_if<AlongResults>(&result)) emit alongFound(*places);
                if (const auto *detour = std::get_if<Detour>(&result)) emit detourFound(detour->first, detour->second);
            }
        });
}

void SearchService::updateDetours(RoutePlan plan, std::vector<std::pair<int, Point2i>> places) {
    using Detour = std::pair<int, StopDetour>;
    start<Detour>(
        [plan = std::move(plan), places = std::move(places)](
            const std::function<void(Detour)> &found, const SearchProgress &progress,
            const std::atomic<bool> &canceled) {
            const RouteCorridor corridor(plan.route, plan.progress);
            for (const auto &[index, place] : places) {
                if (!progress()) return;
                const auto spot = corridor.find(place);
                const auto detour = spot && !spot->isBehind ? calculate_detour(plan, corridor, place, *spot, &canceled)
                                                            : std::optional(StopDetour());
                if (detour) found(Detour(index, *detour));
            }
        },
        [this](const QList<Detour> &detours) {
            for (const Detour &detour : detours) emit detourFound(detour.first, detour.second);
        });
}

void SearchService::findStop(RoutePlan plan, GeoCoord place) {
    start<StopOnRoute>(
        [plan = std::move(plan), place](
            const std::function<void(StopOnRoute)> &found, const SearchProgress &progress,
            const std::atomic<bool> &canceled) {
            const RouteCorridor corridor(plan.route, plan.progress);
            const std::optional<Point2i> point = from_geo(plan.route->pro, place);
            const auto spot = point ? corridor.find(*point) : std::nullopt;
            if (!spot) return;
            StopOnRoute stop{.position = spot->leg, .rough_seconds = spot->detour};
            if (!spot->isBehind) stop.distance = spot->place;
            found(stop);
            if (!progress()) return;
            stop.detour = calculate_detour(plan, corridor, *point, *spot, &canceled);
            if (stop.detour) found(stop);
        },
        [this](const QList<StopOnRoute> &stops) { emit stopFound(stops.last()); });
}

void SearchService::findAddress(std::vector<Map> maps, MapCoord place) {
    start<Address>(
        [maps = std::move(maps), place](
            const std::function<void(Address)> &found, const SearchProgress &, const std::atomic<bool> &canceled) {
            found(find_address(maps, place.point, place.pro, &canceled));
        },
        [this](const QList<Address> &result) { emit addressFound(result.first()); });
}

void SearchService::findCategories(std::vector<Map> maps, std::size_t limit) {
    start<QStringList>(
        [maps = std::move(maps), limit](
            const std::function<void(QStringList)> &found, const SearchProgress &, const std::atomic<bool> &canceled) {
            found(find_categories(maps, limit, canceled));
        },
        [this](const QList<QStringList> &result) { emit categoriesFound(result.first()); });
}

void SearchService::searchText(std::vector<Map> maps, TextRequest request) {
    start<PlaceResults>(
        [search = m_text_search, maps = std::move(maps), request = std::move(request)](
            const std::function<void(PlaceResults)> &found, const SearchProgress &, const std::atomic<bool> &canceled) {
            found(search->find(maps, request, canceled));
        },
        [this](const QList<PlaceResults> &result) { emit placesFound(result.first()); });
}

void SearchService::findDetails(std::vector<Map> maps, PlaceDetailsRequest request) {
    start<PlaceDetails>(
        [maps = std::move(maps), request = std::move(request)](
            const std::function<void(PlaceDetails)> &found, const SearchProgress &, const std::atomic<bool> &canceled) {
            found(find_place_details(maps, request, &canceled));
        },
        [this](const QList<PlaceDetails> &result) { emit detailsFound(result.first()); });
}

void SearchService::findHouses(std::vector<Map> maps, StreetHousesRequest request) {
    start<StreetHouses>(
        [search = m_text_search, maps = std::move(maps), request = std::move(request)](
            const std::function<void(StreetHouses)> &found, const SearchProgress &, const std::atomic<bool> &canceled) {
            found(search->findHouses(maps, request, canceled));
        },
        [this](const QList<StreetHouses> &result) { emit housesFound(result.first()); });
}

void SearchService::prepareText(std::vector<Map> maps) {
    start<PlaceResults>(
        [search = m_text_search, maps = std::move(maps)](
            const auto &, const SearchProgress &, const std::atomic<bool> &canceled) {
            search->prepare(maps, canceled);
        },
        [](const auto &) {});
}

void SearchService::releaseText() {
    /* in this order, otherwise the search could read them again */
    cancel();
    m_text_search->release();
}
