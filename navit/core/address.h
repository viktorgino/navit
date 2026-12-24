#pragma once

#include <atomic>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

#include <QString>

#include "core/map_set.h"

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

    /** For people, for example `Main Street 5, 12345 Springfield, Germany` */
    QString toString() const;
};

/**
 * @brief Finds the addresses of places on the map
 *
 * The maps have the houses and streets, but only few of them tell where a town ends. If the boundary isn't known, the
 * town is guessed from the distance to the centers of the towns and their size.
 *
 * It remembers the towns of the area, which makes it faster for several places that are close to each other.
 */
class AddressFinder {
   public:
    /** @param canceled find() returns as soon as this is set. The result is not complete then. */
    explicit AddressFinder(std::vector<Map> maps, const std::atomic<bool> *canceled = nullptr);

    Address find(Point2i place, enum projection pro);

   private:
    /** The label of a town or a district */
    struct Town {
        ItemRef item;
        Point2i position;
        QString name;
        QString town;   /**< Of a district, if it is known */
        QString postal; /**< One of its postal codes */

        bool isDistrict() const { return item.type.isDistrict(); }
    };
    struct TownsInArea {
        CoordRect area;
        enum projection pro = projection_mg;
        int order = 0;
        std::vector<Town> towns;
    };

    std::vector<Map> m_maps;
    const std::atomic<bool> *m_canceled;
    TownsInArea m_towns;                                           /**< See guessTown() */
    std::unordered_map<MapId, std::vector<int>> m_country_ids;     /**< Of the towns of each map */
    std::unordered_map<ItemRef, QString, ItemRefHash> m_countries; /**< The names for towns */

    static std::optional<Town> read(MapItem &item);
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

/** @brief Get the address of a single place, see AddressFinder */
Address find_address(
    const std::vector<Map> &maps, Point2i place, enum projection pro, const std::atomic<bool> *canceled = nullptr);

/** Get the area that has everything within a distance in meters */
CoordRect area_around(Point2i center, enum projection pro, double distance);
