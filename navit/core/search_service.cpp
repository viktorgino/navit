#include "core/search_service.h"

#include <QElapsedTimer>

/** In ms, the first results are shown right away */
static constexpr int batch_interval = 50;

SearchService::SearchService(QObject *parent) : QObject(parent) {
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

template <class Result, class Search>
void SearchService::start(Search search, void (SearchService::*found)(const QList<Result> &)) {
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
            post([this, found, batch = std::exchange(results, {})] { emit(this->*found)(batch); });
            last.start();
        };
        const auto progress = [&] {
            if (!last.isValid() || last.elapsed() >= batch_interval) flush();
            return !*canceled;
        };
        if (!progress()) return;
        search([&](Result result) { results << std::move(result); }, progress);
        flush();
        post([this] {
            m_canceled.reset();
            emit finished();
        });
    });
}

void SearchService::search(std::vector<Map> maps, SearchRequest request) {
    start<SearchResult>(
        [maps = std::move(maps), request = std::move(request)](
            const std::function<void(SearchResult)> &found, const SearchProgress &progress) {
            search_maps(maps, request, found, progress);
        },
        &SearchService::resultsFound);
}

void SearchService::searchPois(std::vector<Map> maps, PoiRequest request) {
    start<PoiResult>(
        [maps = std::move(maps), request = std::move(request)](
            const std::function<void(PoiResult)> &found, const SearchProgress &progress) {
            search_pois(maps, request, found, progress);
        },
        &SearchService::poisFound);
}
