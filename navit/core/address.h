#pragma once

#include <atomic>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

#include <QString>
#include <QStringList>

#include "core/map_set.h"
#include "core/place_index.h"

/** @brief What is known about the address of a place, everything can be empty */
struct Address {
    QString house_number;
    QString street;
    QString district;
    QString town;
    bool near_street = false; /**< The place isn't right at the street */
    bool near_town = false;   /**< The place is outside of the town, it is the closest one */
    QString postal;           /**< Only if it is certain. A large town has several ones. */
    QString country;          /**< Its name in the language of the user */

    bool operator==(const Address &) const = default;

    /** What is between the commas of toString(), for ShownText::address() */
    QStringList parts() const;
    /** For people, for example `Main Street 5, 12345 Springfield, Germany` */
    QString toString() const;
};

/**
 * @brief Finds the addresses of places in maps that are used together, see find_address() for all maps
 *
 * The maps have the houses and streets, but only few of them tell where a town ends. If the boundary isn't known, the
 * town is guessed from the distance to the centers of the towns and their size.
 *
 * It remembers the towns of the area, which makes it faster for several places that are close to each other.
 */
class AddressFinder {
   public:
    /**
     * @param maps Their items are read. What is only in an index of a map isn't found.
     * @param canceled find() returns as soon as this is set. The result is not complete then.
     */
    explicit AddressFinder(std::vector<Map> maps, const std::atomic<bool> *canceled = nullptr);
    /**
     * @brief Find addresses in a single package, it should have an index of its names
     *
     * The house numbers and towns come from there, that is faster than reading many tiles. Streets without house
     * numbers can't be found by their position there, and that are most of them. So the closest street is read from the
     * tiles and from the data for routes, if there is any: that one has almost no pedestrian streets and paths, and
     * the tiles may only have the names that are drawn. If there is no index, this is all that is used.
     *
     * @param package As from address_maps()
     */
    AddressFinder(const Map &package, const std::atomic<bool> *canceled);

    Address find(Point2i place, enum projection pro) { return match(place, pro).address; }

    /** @brief An address with what is needed to compare it with the one that another map has for the same place */
    struct Match {
        Address address;
        double distance = 0; /**< To the house, the street or the middle of the town, in meters */
        /** `false` if the index of the map can't be read, or not in time. It may have the number of the house. */
        bool is_complete = true;
    };
    Match match(Point2i place, enum projection pro);

   private:
    /** The label of a town or a district */
    struct Town {
        ItemRef item;
        Point2i position;
        QString name;
        QString town;         /**< Of a district, if it is known */
        QString postal;       /**< One of its postal codes */
        QString country = {}; /**< Its name, only from an index */
        /** Of a district: the index has only a #town that is too far away, so the right one isn't in the map */
        bool has_far_town = false;

        bool isDistrict() const { return item.type.isDistrict(); }
    };
    struct TownsInArea {
        CoordRect area;
        enum projection pro = projection_mg;
        int order = 0;
        std::vector<Town> towns;
    };

    /** What there is around a place */
    struct Surroundings;

    std::vector<Map> m_maps;    /**< Only the tiles if there is an index */
    std::vector<Map> m_streets; /**< The same with the data for routes, only if there is an index */
    const std::atomic<bool> *m_canceled;
    Map m_package;                                                 /**< Keeps the #m_index, no map for others */
    const PlaceIndex *m_index = nullptr;                           /**< Of the package, `nullptr` if it has none */
    TownsInArea m_towns;                                           /**< See guessTown() */
    std::unordered_map<MapId, std::vector<int>> m_country_ids;     /**< Of the towns of each map */
    std::unordered_map<ItemRef, QString, ItemRefHash> m_countries; /**< The names for towns */

    static std::optional<Town> read(MapItem &item);
    static std::optional<Town> read(const PlaceIndex::Row &row, enum projection pro);
    void readItems(Surroundings &around, Point2i place, enum projection pro);
    void checkTowns(
        std::vector<PlaceIndex::Row> &places, Point2i place, enum projection pro, const SearchStop &stop) const;
    void readIndex(Surroundings &around, Point2i place, enum projection pro) const;
    void readStreets(Surroundings &around, Point2i place, enum projection pro);
    static double relativeDistance(const Town &town, Point2i place, enum projection pro);
    /** @param name The one of the district, empty for any */
    static const Town *closestDistrict(
        const std::vector<Town> &towns, Point2i place, enum projection pro, const QString &name);
    static const Town *likelyTown(
        const std::vector<Town> &towns, Point2i place, enum projection pro, double max_distance);
    static bool canHaveDistrict(
        const Town &district, const std::vector<Town> &towns, std::span<const Point2i> boundary, Point2i place,
        enum projection pro);
    const Town *guessTown(const std::vector<Town> &nearby, Point2i place, enum projection pro);
    QString countryOf(MapId map) const;
    QString country(const Town &town, enum projection pro);
    int findCountry(const Map &map, const std::vector<int> &ids, const Town &town, enum projection pro) const;
};

/**
 * @brief Get the address of a single place
 *
 * It is always the one of a single package, or of the other maps together: the street of one with the town of another
 * would be wrong if they don't agree. The best one is a house number, then a street, a street that is further away, a
 * town, and a town that the place is outside of. If two are equally good, the package that has the place in its area
 * wins, unless the house or street of the other one is clearly closer. Without such a package the closest one wins.
 *
 * If a package that has the place knows its town, the ones of the others don't count, also if they are closer: they can
 * be on the other side of a border. It is the same for a street that is further away and belongs to another town.
 *
 * A package whose index is missing or can't be read, or not in time, still has the street, and the other maps count as
 * always.
 *
 * @param maps As from address_maps()
 */
Address find_address(
    const std::vector<Map> &maps, Point2i place, enum projection pro, const std::atomic<bool> *canceled = nullptr);

/** @brief The maps for find_address(): the ones that are enabled for MapUse::Search. A package without a usable index
 * is one of them too, its tiles still have the streets and towns. */
std::vector<Map> address_maps(const MapCollection &maps);

/** Get the area that has everything within a distance in meters */
CoordRect area_around(Point2i center, enum projection pro, double distance);
