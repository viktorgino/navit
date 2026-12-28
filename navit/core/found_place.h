#pragma once

#include <chrono>
#include <cstddef>
#include <optional>
#include <vector>

#include <QList>
#include <QString>
#include <QStringList>

#include "core/address.h"
#include "core/bookmarks_store.h"
#include "core/geo_coord.h"
#include "core/item_type.h"
#include "core/opening_hours.h"

/**
 * @file
 * @brief The search for a text in all maps that have a PlaceIndex: what is asked, and what the user gets
 *
 * All of this are plain values. They are made on the thread of the search, and can be used without the maps.
 */

/** @brief What the user is looking for */
struct TextRequest {
    QString text; /**< As it was typed. It never gets into the log: it can be where somebody lives. */
    /** Results that are close to it are better. The vehicle, or the center of the map if the user has moved it. */
    GeoCoord center;
    std::optional<GeoCoord> vehicle = {}; /**< For the distances. They are from the #center if it isn't known. */
    bool exact = false;                   /**< Don't correct typing errors, and don't leave out words */
    std::size_t limit = 50;               /**< Number of results, a driver gets less */
    /**
     * After this time there is what was found until then, see PlaceResults::is_complete. Opening the maps doesn't
     * count.
     *
     * Only strange texts with many words should reach it. All 840 searches of `navit_search_quality` need less than
     * 50 ms on a PC, and less than 1 s with a simulated SD card that is slow and has nothing in the memory. If the time
     * is over that isn't bad: what the text means most likely is asked for first.
     */
    std::chrono::milliseconds time_limit{1000};
    QList<SavedPlace> saved = {}; /**< Favourites and so on, which are searched as well. Best first. */
    /** The regions whose maps can't even be asked, for PlaceResults::failed. See
     * MapCollection::regionsWithoutSearch(). */
    QStringList failed_regions = {};
};

/**
 * @brief A row of a PlaceIndex
 *
 * It can always be compared, also after the map was closed: no other map gets the same MapId while the program runs. To
 * ask for more, look for the map in the current ones with find_map(). Never save it.
 */
struct PlaceRef {
    MapId map = MapId::None;
    qint64 row = 0; /**< See PlaceIndex::Row::id */

    explicit operator bool() const { return map != MapId::None; }
    bool operator==(const PlaceRef &) const = default;
};

/** @brief One of the results */
struct FoundPlace {
    enum class Kind { Town, Street, House, Postcode, Poi, Coordinates, Saved };

    Kind kind = Kind::Town;
    PlaceRef ref;  /**< Of a house it is its street. None for postcodes, coordinates and saved places. */
    ItemType item; /**< For the icon, `type_none` if there is none */
    QString tag;   /**< What it is, like `amenity=dentist`. See PlaceIndex::Row::tag */
    QString icon;  /**< Only for ItemType::isCustomPoi() */
    /** The one that fits to the text best. Of a house it is the one of the street. A point of interest without a name
     * has its brand here, otherwise who operates it, or nothing: then the user has to see what it is. Coordinates have
     * the name from the link that they are from, if there is one. */
    QString name;
    QString other_name; /**< The one on the signs, if #name is another one, for example in another language */
    Address address;    /**< What the index knows. Everything can be empty. */
    /** The row of the town in the #address, in the same map as #ref. 0 if it isn't known. For the other rows of a
     * street and their houses, see PlaceIndex::Query::town: the name isn't enough, two towns can have the same one. */
    qint64 town_row = 0;
    QString context; /**< Tells it from others with the same name, like `Castle, Cardiff` */
    GeoCoord position;
    std::optional<int> distance; /**< In meters, in a straight line */
    /** Around here: the house is estimated from its neighbours, or it is the middle of several postcodes */
    bool approximate = false;
    bool has_numbers = false; /**< A street whose house numbers can be shown */
    QString missing_number;   /**< The house number in the text, if the map doesn't have it in this street */
    /** Which one of TextRequest::saved it is, for its icon. Only of the kind `Saved`. */
    std::optional<int> saved;
    /** Only of a point of interest or a saved one, and only for a list. PlaceController reads the details. */
    PlaceHours hours;
    /** The text was a link with a route, and this is its destination. The user has to know that the rest is missing. */
    bool from_route = false;

    bool operator==(const FoundPlace &) const = default;
};

/** @brief Everything that was found for a text. There is one of these for each text, never a part of it. */
struct PlaceResults {
    /** @brief The text means a kind of place, and not one with this name: "petrol station near Tenby" */
    struct Category {
        /** See SearchCategory. Several ones if the text means all of them: a "garage" sells petrol or repairs cars. */
        QStringList ids;
        /** The name of the place, empty for "near me". If it has none, it is what the user calls it: "car park" */
        QString place;
        GeoCoord center;

        bool operator==(const Category &) const = default;
    };

    /** Best first. With a #category its closest ones come first, then others that only have the words of the text. */
    std::vector<FoundPlace> places;
    std::optional<Category> category;
    /**
     * What was searched instead, because there is nothing for the whole text. It is for the first ones of the #places,
     * so it can also be there if others have the whole text. Empty if nothing was changed.
     *
     * Either typing errors were corrected, or #leaves_words_out. TextRequest::exact searches only for the text.
     */
    QString corrected_text;
    /** The #corrected_text lacks some words, because there is nothing that has all of them. The others can also be
     * corrected. */
    bool leaves_words_out = false;
    /** The text has something like "open now". So what is closed was left out, and the places without hours come behind
     * the open ones. If all are closed they are there nevertheless. It isn't set if no map has any hours. */
    OpenFilter open = OpenFilter::None;
    /** `false` if there was no time to ask for everything. Then an empty list doesn't mean that there is nothing. */
    bool is_complete = true;
    /* the regions in the language of the user, see RegionPackage::name() */
    QStringList searched; /**< Without the ones that failed */
    QStringList failed;   /**< Their index can't be read (now) or is too slow, so something may be missing */

    bool operator==(const PlaceResults &) const = default;
};
