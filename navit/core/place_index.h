#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include <QString>
#include <QStringList>
#include <QStringView>

#include "core/geo_coord.h"
#include "core/item_type.h"

/**
 * @file
 * @brief What a map with an index of all its names offers, the plugin for the packages implements it
 *
 * It only looks things up. What the text of the user means, which questions are asked for it and which result is the
 * best one is decided by who asks: that is the same for all maps, see core/found_place.h for its results.
 */

/** @brief Tells a search whether to go on: it can be canceled, and it can have a time limit */
class SearchStop {
   public:
    using Clock = std::chrono::steady_clock;

    /** Never stops */
    SearchStop() = default;
    /** @param canceled Is set by another thread. Has to exist as long as this and its copies, can be `nullptr`. */
    explicit SearchStop(const std::atomic<bool> *canceled, Clock::time_point end = Clock::time_point::max())
        : m_canceled(canceled), m_end(end) {}

    /** @return The same, but with a time limit for the next step as well */
    SearchStop within(Clock::duration time) const {
        return SearchStop(m_canceled, std::min(m_end, Clock::now() + time));
    }
    /** @return The same with more time, for something that shouldn't count */
    SearchStop extended(Clock::duration time) const {
        return SearchStop(m_canceled, m_end == Clock::time_point::max() ? m_end : m_end + time);
    }
    /** @return The same without a limit for the time */
    SearchStop onlyCanceled() const { return SearchStop(m_canceled); }
    /** @return The time until the end, the longest possible one if there is no limit */
    Clock::duration left() const {
        return m_end == Clock::time_point::max() ? Clock::duration::max() : m_end - Clock::now();
    }

    /** Nobody wants the result any more */
    bool isCanceled() const { return m_canceled && *m_canceled; }
    /** Return with what was found so far, because of one or the other. Look at this about once in a millisecond. */
    bool isDue() const { return isCanceled() || (m_end != Clock::time_point::max() && Clock::now() >= m_end); }

   private:
    const std::atomic<bool> *m_canceled = nullptr;
    Clock::time_point m_end = Clock::time_point::max();
};

/**
 * @brief The towns, streets and points of interest of a map by their names and positions
 *
 * It belongs to the driver of its map, so who uses it has to keep the Map. The results are plain values, they stay
 * valid.
 *
 * All functions can be called by several threads at the same time. They read from the disk, also has(), which may be
 * the first one that opens the file: nothing of this is for the thread of the GUI or the core.
 *
 * **When a function is stopped** it returns what it has found so far. After isCanceled() the caller has to throw it
 * away. Each row, house and so on in it is complete, so this can also be nothing at all.
 *
 * **Errors** aren't told apart from "nothing found" by the results. If the data can't be read the index logs that once,
 * finds nothing from then on, and failed() is true. So it is enough to ask for that at the end of a search. If the disk
 * was only too slow, the index tries it again some seconds later. Until then it has failed as well.
 *
 * **There is no other reason for a result that isn't complete**, except where Rows::complete or vocabulary() say so. If
 * the SearchStop isn't due and the index hasn't failed, then the map really doesn't have a house number, a postcode or
 * a category that isn't in the result.
 *
 * All texts come from the map. They can be long, and have HTML or line breaks.
 */
class PlaceIndex {
   public:
    PlaceIndex() = default;
    PlaceIndex(const PlaceIndex &) = delete;
    PlaceIndex &operator=(const PlaceIndex &) = delete;
    virtual ~PlaceIndex() = default;

    enum class Type {
        Place,  /**< A town, a village, a district, but also an island or a farm */
        Street, /**< All pieces with the same name in the same place. A long street has several rows. */
        Poi,    /**< A point of interest */
    };

    /** @brief A place, street or point of interest. Everything but #id, #type and #position can be missing. */
    struct Row {
        /** Only one row of the index has it, whatever its type is. It must not be saved: another build of the map has
         * other ones. */
        qint64 id = 0;
        Type type = Type::Place;
        ItemType item;     /**< For the icon, `type_none` if there is none for the #tag */
        QString tag;       /**< What it is, like `amenity=dentist` or `place=town`. Streets have none. */
        QStringList names; /**< The one on its signs is the first, then the ones in other languages and older ones */
        QString brand;     /**< Of a point of interest. If it has a name, it is found by this too. */
        /** Who runs a point of interest. Only to show something if it has no name and no #brand, it isn't found by
         * this. */
        QString operated_by;
        /* Where a point of interest is. Without a #house_number the street is often only the nearest one, so it has to
         * be shown like that, see Address::near_street. */
        QString street;
        QString house_number;
        /* what a row is in, never the row itself: a town has no #town */
        QString district;
        QString town; /**< Also a village. If it isn't in one, it is the closest one. */
        /** The #id of the #town, 0 if it isn't known. Two towns can have the same name. */
        qint64 town_id = 0;
        QString county;
        QString country;  /**< ISO 3166-1 alpha 2, see find_country() */
        QString postcode; /**< Only if there is just one */
        /** The names of all towns and counties that it can be found by, in all languages. To compare them with the
         * words of the user, not to be shown. */
        QStringList context;
        GeoCoord position;        /**< Of a street it is on the street, near its middle */
        bool has_numbers = false; /**< Whether houses() has something for the street */
        qint64 osm = 0; /**< 4 * id + 0 for a node, 1 for a way, 2 for a relation of OpenStreetMap. 0 for streets. The
                           same object can be in two maps. */

        bool operator==(const Row &) const = default;
    };
    struct Rows {
        std::vector<Row> rows;
        /** `false` if there may be more, because of the limit, a stop or an error */
        bool complete = true;
    };

    /** @brief What a row can have for a word of the user, see SearchWords::alternatives() */
    struct Word {
        /** In the form of normalised_words(). If it has several words with spaces between them, the row needs all of
         * these. */
        QString text;
        /** It may go on, because the user is still typing: each word that begins with it counts. Of several words only
         * the last one may. */
        bool open = false;

        bool operator==(const Word &) const = default;
    };
    /** @brief Words that a row has to have, in its names or the ones of its towns and counties */
    struct Query {
        /** A row needs one alternative of each entry. Nothing is found without any entry, or if one is empty. */
        std::vector<std::vector<Word>> words;
        std::optional<Type> type = {};
        /** Only streets that belong to the place with this id, see Row::town_id. Also if it is only the town of their
         * district, or the town in some of their addresses. */
        std::optional<qint64> town = {};
        /** Only what is close to it. How far that is is up to the index, but everything within about 10 km has to be
         * there. It is for a second try if the first one wasn't complete. */
        std::optional<GeoCoord> around = {};
        int limit = 100;
    };
    /** @return For each type the most important ones first, for example cities before villages. How well the names fit
     * doesn't matter. */
    virtual Rows find(const Query &query, const SearchStop &stop) const = 0;

    /** @brief What is around a position */
    struct Nearest {
        GeoCoord center;
        double distance = 1000; /**< In meters */
        /** `Place` or `Poi`. For streets there is streetsAround(). */
        Type type = Type::Poi;
        QStringList tags = {}; /**< Any of these, all if it is empty. See SearchCategory::tags */
        int limit = 50;
        /** Also what isn't for everybody, like a private car park. Its details say so. */
        bool restricted = false;
    };
    /** @return The closest ones first */
    virtual Rows nearest(const Nearest &query, const SearchStop &stop) const = 0;
    /** @brief What is around a long way, for example a route. It is made for hundreds of kilometers. */
    struct Along {
        /** The south-west and the north-east corner of each area. Usually they are small, and one after the other. */
        std::vector<std::pair<GeoCoord, GeoCoord>> areas;
        QStringList tags = {}; /**< Any of these, see Nearest::tags. Not all if it is empty, unless there are #words. */
        std::vector<std::vector<Word>> words = {}; /**< See Query::words */
    };
    /** @brief A point of interest without what is known about it, to look at thousands of them */
    struct Spot {
        qint64 id = 0; /**< Of its row, see rows() */
        GeoCoord position;
        bool has_name = false; /**< Most car parks have none */

        bool operator==(const Spot &) const = default;
    };
    struct Spots {
        std::vector<Spot> spots;
        /** `false` if there may be more, because of a stop, an error or because there are too many of them */
        bool complete = true;
    };
    /** @return All in the areas in any order, and some that are a bit further away. Without what isn't for everybody.
     */
    virtual Spots along(const Along &query, const SearchStop &stop) const = 0;
    /** @param ids Of rows, others are ignored. Up to some hundred.
     * @return In any order */
    virtual Rows rows(std::span<const qint64> ids, const SearchStop &stop) const = 0;
    /**
     * @brief Get the streets that have a house around a position, to look for that house
     *
     * Streets without house numbers are never found.
     *
     * @param distance In meters
     * @return All of them, in any order. There can also be some that are a bit further away.
     */
    virtual Rows streetsAround(const GeoCoord &center, double distance, const SearchStop &stop) const = 0;

    /** @brief A house, or several ones with a number like `29-31` */
    struct House {
        qint64 street = 0; /**< The id of its street */
        QString number;    /**< As in the map, also `12a` or `Flat 1;Flat 2` */
        GeoCoord position;
        QString postcode;
        bool estimated = false; /**< Only the numbers at both ends of the row of houses are known */

        bool operator==(const House &) const = default;
    };
    /**
     * @param streets The ids of rows. Ask for all of them at once, others are ignored.
     * @return The numbers of a street in their order. The streets are in the order of the parameter.
     */
    virtual std::vector<House> houses(std::span<const qint64> streets, const SearchStop &stop) const = 0;

    /** @brief The middle of the addresses with a postcode */
    struct Postcode {
        QString name; /**< As it is written, like `CF10 1EP`. For several ones it is what they begin with. */
        GeoCoord position;
        QString district;
        QString town;
        QString county;
        /** It is the middle of so many ones. Two maps can have different parts of them. */
        int count = 1;
    };
    /**
     * @brief Find a postcode, or the middle of all that begin the same
     *
     * @param code Capital letters and digits without a space
     * @param length How long the whole code is. If it is longer than `code`, these are all codes with this length that
     * begin with it: `SA1` with a length of 6 has `SA1 1AA`, but not `SA10 1AA`.
     * @return Nothing if there is none, or if there are far more of them than in a town. The caller can ask again for a
     * shorter beginning, and call that approximate.
     */
    virtual std::optional<Postcode> postcode(const QString &code, int length, const SearchStop &stop) const = 0;

    /** @brief A property of a point of interest */
    struct Detail {
        qint64 poi = 0; /**< The id of its row */
        QString key;    /**< As in OpenStreetMap, like `phone`, `opening_hours` or `socket:type2:output` */
        QString value;  /**< As somebody has written it there. It isn't checked. */

        bool operator==(const Detail &) const = default;
    };
    /** @param pois The ids of rows. Ask for all of them at once, others are ignored. */
    virtual std::vector<Detail> details(std::span<const qint64> pois, const SearchStop &stop) const = 0;
    /** @brief Whether some places have the detail `hours`, which the map compiler has made of their `opening_hours`.
     * If a place doesn't have it nevertheless, that text was too difficult. */
    virtual bool hasHours(const SearchStop &) const { return false; }

    /**
     * @brief Get all words of the index, to find the ones that are similar to a word with a typing error
     *
     * This takes long, so the caller should keep them. The words that the index only uses for itself are left out.
     *
     * @param found Is called for each word in alphabetical order, and with the number of rows that have it. The word
     * only exists during the call. It must not ask the index for something else, that can wait for the end of this.
     * @return `false` if some are missing, because it was stopped or there was an error
     */
    virtual bool vocabulary(
        const std::function<void(QStringView word, int rows)> &found, const SearchStop &stop) const = 0;

    /** @brief Whether there is any point of interest with one of these tags. If not, the category isn't offered. */
    virtual bool has(const QStringList &tags) const = 0;

    /** @brief Whether the data couldn't be read, in this search or in another one. It stays like that, unless the disk
     * was only too slow: then the first question after a break can make it `false` again. */
    virtual bool failed() const = 0;

    /**
     * @brief Open the file, if that wasn't done yet
     *
     * Each question does the same. This is for a search with a time limit: the time to open the file shouldn't be a
     * part of it. If that takes too long the index has failed, for a while.
     */
    virtual void open(const SearchStop &) const {}
    /**
     * @brief Read all of the file and look for damage, before it is used for the first time
     *
     * @return Also `false` if it was stopped
     */
    virtual bool isIntact(const SearchStop &) const { return !failed(); }
    /** @brief Read what most searches need, so that the first one doesn't have to wait for a slow disk. That can take
     * some seconds, and it doesn't matter if it is stopped. */
    virtual void readAhead(const SearchStop &) const {}
    /**
     * @brief Tell the index at the end of a search whether it was fast enough
     *
     * It can't know that: a question that takes too long is stopped like one that nobody needs any more. If it is too
     * slow again and again it should fail for a while, so that not every search has to wait for it.
     */
    virtual void rate(bool) const {}
};
