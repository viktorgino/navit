#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

#include "core/coordinates.h"
#include "core/map_driver.h"
#include "point2i.h"

struct GroundPart;

/**
 * @brief A square of the world: it is divided into four, each of them into four again, and so on
 *
 * The same squares as the ones of maptool, which divides the maps and the sea with them.
 */
struct SeaSquare {
    int level = 0; /**< 0 is the whole world */
    int x = 0;     /**< From west to east */
    int y = 0;     /**< From south to north */

    bool operator==(const SeaSquare &) const = default;

    /** The square that covers an area, nothing if it isn't one of them */
    static std::optional<SeaSquare> from(const CoordRect &area);
    CoordRect area() const;
    constexpr SeaSquare child(int i) const { return {level + 1, x * 2 + (i & 1), y * 2 + (i >> 1)}; }
    constexpr SeaSquare ancestor(int of_level) const {
        return {of_level, x >> (level - of_level), y >> (level - of_level)};
    }
};

/**
 * @brief Remembers how much land a map has in the squares that were asked for
 *
 * It can be used by several threads at the same time.
 */
class LandCounter {
   public:
    /** Enough to be sure that there is land */
    static constexpr int max_count = 50;

    /**
     * @param limit More isn't counted
     * @return The number of streets, buildings, woods and so on. Nothing if they were not counted up to there yet.
     */
    std::optional<int> count(const SeaSquare &square, int limit = max_count) const;
    /** @brief Count them, this reads the map until there are enough */
    void read(const MapDriver &map, const SeaSquare &square, int limit = max_count);

   private:
    struct Count {
        int number = 0;
        bool is_all = false; /**< Otherwise there can be more */
    };
    mutable std::mutex m_mutex;
    std::unordered_map<std::uint64_t, Count> m_counts;

    static std::uint64_t key(const SeaSquare &square);
};

/**
 * @brief Finds out where the sea is if there are several maps
 *
 * The map of a region doesn't know what is outside of it. maptool fills all of that with squares of sea, up to the
 * whole world: without this the land of each map would be hidden by the sea of the others.
 *
 * It is decided for each square, as small as they are in the maps:
 *  - If a map has a coast in it, that is drawn. At the border of a region the coast is cut off: if another map has a
 *    coast there too, or if it has something there but no sea, the map with the most land is right.
 *  - Otherwise there is no sea if a map says so that has anything around there. A map without anything there can't know
 *    it: there are gaps between the squares of sea at the border of a region. Next to the coast of another map, it
 *    needs more than the end of a bridge in the square itself.
 *  - Large squares of sea with lots of streets and houses of the same map are wrong, too. Where a package ends the map
 *    has nothing on the other side: there it is decided for smaller squares.
 *
 * It is used like a reader: add() all of the sea, then next() returns what is left of it.
 */
class SeaMerger : public ItemReader {
   public:
    struct Source {
        const MapDriver *map;
        LandCounter *land;
    };

    /**
     * @param sources The maps, they have to exist as long as this
     * @param area The part of the world that is needed
     * @param order Level of detail, see MapSelection
     * @param ground Where packages are drawn above the sea, it has to exist as long as this. `nullptr` if there are
     * none.
     */
    SeaMerger(std::vector<Source> sources, const CoordRect &area, int order, const GroundPart *ground = nullptr);

    /** @param source Index of the map that has the current item of the reader, which has to be type_poly_water_tiled */
    void add(std::size_t source, ItemReader &reader);

    /** Returns Step::Busy after a map was read, so that the caller can do something else in between */
    Step next() override;
    bool find(ItemId) override { return false; }
    std::span<const Point2i> coords() override { return m_result[m_current].points; }
    bool attribute(enum attr_type, std::size_t &, Attribute &) override { return false; }

   private:
    struct Polygon {
        std::size_t source;
        ItemRef item;
        CoordRect bounds;
        std::optional<SeaSquare> square; /**< Otherwise it has a coast */
        PointList points;
    };
    struct Result {
        ItemRef item;
        PointList points;
    };
    struct Question {
        std::size_t source;
        SeaSquare square;
        int limit;
    };
    /** How much of a square is sea. It is only added to the result if it isn't, so that the parts can be joined. */
    enum class Sea { None, Part, All };

    std::vector<Source> m_sources;
    CoordRect m_area;
    const GroundPart *m_ground;
    int m_land_level;  /**< Of the squares in which land is counted, smaller ones are only used at the coast */
    int m_coast_level; /**< Of the smallest ones there, there are too many of them if the whole country is visible */
    std::vector<Polygon> m_polygons;

    std::vector<Question> m_questions; /**< What has to be counted before the sea is known */
    std::vector<Result> m_result;
    std::size_t m_next = 0, m_current = 0;
    bool m_finished = false;

    bool hasBorder(const SeaSquare &square) const;
    Sea merge(const SeaSquare &square, const std::vector<const Polygon *> &polygons);
    Sea decide(const SeaSquare &square, const std::vector<const Polygon *> &polygons);
    /** @return The map that is right in a square with a coast. Nothing if the land has to be counted first. */
    std::optional<std::size_t> bestSource(const SeaSquare &square, const std::vector<const Polygon *> &polygons);
    /** @return How much a map has in the square, up to a limit. Nothing if it has to be counted first. */
    std::optional<int> countLand(std::size_t source, const SeaSquare &square, int limit);
    /** @return Whether a map has that much, up to LandCounter::max_count. Nothing like above. */
    std::optional<bool> hasLand(std::size_t source, const SeaSquare &square, int count);
    /** @return Whether the map has streets and houses everywhere in the square, nothing like above */
    std::optional<bool> isFullOfLand(std::size_t source, const SeaSquare &square);
    void addSquare(const SeaSquare &square, const ItemRef &item);
};
