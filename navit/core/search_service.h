#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <vector>

#include <QList>
#include <QObject>
#include <QThreadPool>

#include "core/map_search.h"
#include "navit_core_export.h"

/**
 * @brief Searches in the background
 *
 * There is only one search at a time, starting another one cancels it. The signals are emitted by the thread that this
 * belongs to, and never for a search that was canceled. The maps are kept until the search has stopped.
 */
class NAVIT_CORE_EXPORT SearchService : public QObject {
    Q_OBJECT

   public:
    explicit SearchService(QObject *parent = nullptr);
    ~SearchService() override;

    /** @param maps The ones to search in, see MapCollection::maps() */
    void search(std::vector<Map> maps, SearchRequest request);
    void searchPois(std::vector<Map> maps, PoiRequest request);
    /** Get the address of a place, see find_address() */
    void findAddress(std::vector<Map> maps, MapCoord place);
    void cancel();
    bool isRunning() const { return m_canceled != nullptr; }

   signals:
    /** Some more results, they are collected for a short time */
    void resultsFound(const QList<SearchResult> &results);
    void poisFound(const QList<PoiResult> &results);
    /** All results of searchPois() were there */
    void poisComplete(const PoiSummary &summary);
    /** The only result of findAddress(), everything is empty if nothing is known about the place */
    void addressFound(const Address &address);
    void finished();

   private:
    using Canceled = std::shared_ptr<std::atomic<bool>>;

    QThreadPool m_pool;
    Canceled m_canceled; /**< Of the current search, `nullptr` if there is none */

    template <class Result, class Search, class Found>
    void start(Search search, Found found);
};
