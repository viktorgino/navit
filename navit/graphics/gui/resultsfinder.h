#pragma once

#include <algorithm>
#include <vector>

#include <QObject>

#include "core/found_place.h"
#include "core/map_set.h"

/**
 * @brief The search behind NavitResultsModel
 *
 * It works in the background, and there is only one search at a time. The functions and the signal belong to the thread
 * of the user interface, and nothing of it waits for a search.
 *
 * The core has a class PlaceFinder. No class here may have the same name: the linker takes one destructor for both of
 * them, also if they are in different libraries.
 */
class ResultsFinder : public QObject {
    Q_OBJECT

   public:
    using QObject::QObject;

    /** @return Whether one of the maps can be searched for a text. They have to be the ones for MapUse::Search. */
    virtual bool canSearch(const std::vector<Map> &maps) const {
        return std::ranges::any_of(maps, [](const Map &map) { return map.driver().placeIndex() != nullptr; });
    }
    /**
     * @brief Start a search instead of the last one
     *
     * There is one found() with everything for it, unless another one or cancel() comes first.
     *
     * @param number For found(), so that a late result of an old search does no harm
     */
    virtual void search(int number, std::vector<Map> maps, TextRequest request) = 0;
    /** Read what the first search needs, because the user is about to type */
    virtual void prepare(std::vector<Map> maps) = 0;
    virtual void cancel() = 0;
    /** The user has finished: cancel(), and free the memory that only a search needs. The next one reads it again. */
    virtual void release() = 0;

   signals:
    void found(int number, const PlaceResults &results);
};
