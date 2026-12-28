#pragma once

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

#include <QList>
#include <QObject>
#include <QThreadPool>

#include "core/along_route.h"
#include "core/found_place.h"
#include "core/map_search.h"
#include "core/place_details.h"
#include "core/route_plan.h"
#include "core/stop_detour.h"
#include "core/street_houses.h"
#include "navit_core_export.h"

class TextSearch;

/**
 * @brief Searches in the background
 *
 * There is only one search at a time, starting another one cancels it. The signals are emitted by the thread that this
 * belongs to, and never for a search that was canceled. The maps are kept until the search has stopped.
 *
 * No function waits for a search, only the destructor does. That takes some milliseconds, or as long as the disk needs
 * for a single block.
 */
class NAVIT_CORE_EXPORT SearchService : public QObject {
    Q_OBJECT

   public:
    explicit SearchService(QObject *parent = nullptr);
    ~SearchService() override;

    /**
     * @brief Search for a step of an address, see TextSearch::findStep()
     *
     * There are any number of resultsFound() and one stepComplete().
     *
     * @param maps The ones to search in, see MapCollection::maps()
     */
    void search(std::vector<Map> maps, SearchRequest request);
    void searchPois(MapCollection maps, PoiRequest request);
    /**
     * @brief Find places along a route, and then the detour to each of them
     *
     * There is one alongFound(), and then a detourFound() for each place as soon as it is known. If the streets of the
     * route are slow to read some of them can be missing, see #max_detour_time.
     *
     * @param plan See Router::plan()
     */
    void searchAlong(MapCollection maps, AlongRequest request, RoutePlan plan);
    /**
     * @brief Calculate the detours to some places again, because the vehicle has passed where the way to them began
     *
     * There is a detourFound() for each of them. One that is behind the vehicle by now isn't reachable.
     *
     * @param places In the projection of the route, each one with its index for detourFound()
     */
    void updateDetours(RoutePlan plan, std::vector<std::pair<int, Point2i>> places);
    /** No other detour is begun after this time. With routing data all of them need less than a second. */
    static constexpr std::chrono::seconds max_detour_time{15};
    /**
     * @brief Find where a place would be a stop of the trip, and how much longer that takes
     *
     * There is a stopFound() at once, and a second one with the detour. Nothing comes if the place is too far away from
     * the route, see RouteCorridor::kWidth.
     */
    void findStop(RoutePlan plan, GeoCoord place);
    /** Get the address of a place, see find_address() */
    void findAddress(std::vector<Map> maps, MapCoord place);
    /** Get the kinds of places that the maps have, see find_categories() */
    void findCategories(std::vector<Map> maps, std::size_t limit);
    /**
     * @brief Find what a text means, see find_places()
     *
     * There is one placesFound() for it with everything, unless another search or cancel() comes first. That is also so
     * if there is no map with an index: a text can have coordinates.
     *
     * @param maps See MapCollection::maps(MapUse::Search). The ones without an index of all names are ignored.
     */
    void searchText(std::vector<Map> maps, TextRequest request);
    /** Get what the maps know about a point of interest, see find_place_details() */
    void findDetails(std::vector<Map> maps, PlaceDetailsRequest request);
    /**
     * @brief Find all numbers of a street that searchText() has found, see find_street_houses()
     *
     * There is one housesFound() for it, unless another search or cancel() comes first.
     *
     * @param maps The current ones, as for searchText()
     */
    void findHouses(std::vector<Map> maps, StreetHousesRequest request);
    /**
     * @brief Open the maps and read what the first searchText() needs, so that this one is faster
     *
     * It is for the moment when the user is about to type. The search does it as well, but it can take seconds if the
     * disk is slow and nothing of the maps is in the memory. finished() is emitted at the end. What was read isn't lost
     * if a search or cancel() comes earlier.
     *
     * All words of the maps are read as well, to correct typing errors. That goes on after finished().
     */
    void prepareText(std::vector<Map> maps);
    /**
     * @brief Free the memory for searchText()
     *
     * It is for the moment when the user has finished searching. This stops the search, and the words of the maps are
     * forgotten: some megabytes, depending on the maps. The next prepareText() or searchText() reads them again. It
     * doesn't wait for anything, and there is no signal.
     */
    void releaseText();
    void cancel();
    bool isRunning() const { return m_canceled != nullptr; }

   signals:
    /** Some more results, they are collected for a short time */
    void resultsFound(const QList<SearchResult> &results);
    /** All results of search() were there */
    void stepComplete(const StepSummary &summary);
    void poisFound(const QList<PoiResult> &results);
    /** All results of searchPois() were there */
    void poisComplete(const PoiSummary &summary);
    /** The first result of searchAlong(), also if there are no places */
    void alongFound(const AlongResults &results);
    /** @param index Of AlongResults::places */
    void detourFound(int index, const StopDetour &detour);
    /** See findStop() */
    void stopFound(const StopOnRoute &stop);
    /** The only result of findAddress(), everything is empty if nothing is known about the place */
    void addressFound(const Address &address);
    /** The only result of findCategories() */
    void categoriesFound(const QStringList &ids);
    /** The only result of searchText(), also if nothing was found */
    void placesFound(const PlaceResults &results);
    /** The only result of findDetails(), everything is empty if nothing was found */
    void detailsFound(const PlaceDetails &details);
    /** The only result of findHouses(), also if there are none */
    void housesFound(const StreetHouses &houses);
    void finished();

   private:
    using Canceled = std::shared_ptr<std::atomic<bool>>;

    QThreadPool m_pool;
    Canceled m_canceled; /**< Of the current search, `nullptr` if there is none */
    const std::shared_ptr<TextSearch> m_text_search;

    template <class Result, class Search, class Found>
    void start(Search search, Found found);
};
