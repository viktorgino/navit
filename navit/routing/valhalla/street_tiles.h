#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "core/item_type.h"
#include "tile_index.h"

struct StreetTile;

/**
 * @brief A part of a road between two junctions, or where something changes
 *
 * Valhalla has two edges for each of them, one for each direction. The one that is called `forward` stands for the
 * street, because its line and its flags have the same direction.
 */
struct TileStreet {
    ItemType type;
    int flags = 0;       /**< AF_* of core/street_flags.h */
    int speed_limit = 0; /**< In km/h, 0 if it isn't known or if there is none */
    int lanes = 0;       /**< In the direction of the street */
    bool bridge = false;

    /* for the functions of StreetTiles, these are parts of the file */
    const StreetTile *tile = nullptr;
    std::span<const std::byte> names, line;
    std::uint64_t end = 0; /**< Number of the junction where it ends */
};

/**
 * @brief Finds the roads in the tiles of Valhalla
 *
 * It never uses a position or a size of the file without checking it: Valhalla itself trusts them, and the file comes
 * from the internet. A road with wrong data is left out, or has a wrong name. That is all, a wrong value can't be
 * told from a right one.
 *
 * Can be used by several threads at the same time.
 */
class StreetTiles {
   public:
    using Coordinate = std::pair<double, double>; /**< Latitude and longitude in degrees */

    struct Area {
        double south, west, north, east; /**< In degrees */
    };
    /** Where to look for streets: a square of 0.05 degrees, or a whole tile */
    struct List {
        const StreetTile *tile;
        std::optional<int> square;
    };
    struct Direction {
        std::uint64_t street;
        int direction; /**< 1 or -1 */
    };
    struct Names {
        std::string_view name;
        /** Like "A48" or "A48;A4232". Without a European one like "E 30" if there is another one before it. In the
         * United Kingdom and Ireland it is always left out, because it isn't on the signs there. */
        std::string_view numbers;
    };

    /**
     * @param tiles What read_tile_index() has found, the data has to exist as long as this
     * @throws std::runtime_error if the parts of a tile aren't inside of it
     */
    explicit StreetTiles(std::span<const RoutingTile> tiles);
    ~StreetTiles();
    StreetTiles(const StreetTiles &) = delete;
    StreetTiles &operator=(const StreetTiles &) = delete;

    /** @param area Everything if it isn't set */
    std::vector<List> lists(const std::optional<Area> &area) const;
    /**
     * @brief Add the numbers of the streets of a list
     *
     * The same one can also be in another list, except if they are read without an area.
     *
     * @param area Leaves out the ones that are too far away from it for their length
     */
    void read(const List &list, const std::optional<Area> &area, std::vector<std::uint64_t> &streets) const;

    /**
     * @brief The street that an edge of Valhalla belongs to
     * @return Nothing if there is no such edge, or if it isn't a street: the shortcuts are other ones once more
     */
    std::optional<Direction> streetOf(std::uint64_t edge) const;
    /** @return The edge of Valhalla for a direction of a street, the opposite of streetOf() */
    std::optional<std::uint64_t> edgeOf(const Direction &street) const;
    /** @brief The streets that begin where another one ends, one of them is the way back */
    std::vector<Direction> streetsAfter(const Direction &street) const;
    /** @param street A number from read() or streetOf(). Everything else gives nothing. */
    std::optional<TileStreet> find(std::uint64_t street) const;

    /** @return `false` if it is damaged */
    static bool readLine(const TileStreet &street, std::vector<Coordinate> &line);
    /** @param[out] buffer For the numbers, if there are several */
    Names names(const TileStreet &street, std::string &buffer) const;
    static int layer(const TileStreet &street);
    /** @return Two letters, empty if it isn't known */
    std::string country(const TileStreet &street) const;

   private:
    std::vector<StreetTile> m_tiles;
    std::unordered_map<std::uint32_t, const StreetTile *> m_numbers;

    const StreetTile *tileOf(std::uint64_t number) const;
    std::optional<std::uint64_t> oppositeOf(const StreetTile &tile, std::uint64_t edge) const;
};
