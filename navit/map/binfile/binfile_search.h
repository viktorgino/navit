#pragma once

#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

#include "binfile_reader.h"

/** @brief Keeps the town of the last search for streets, a map without an index needs it for the house numbers */
class LastTown {
   public:
    std::optional<ItemId> get() const {
        const std::lock_guard lock(m_mutex);
        return m_id;
    }
    void set(ItemId id) {
        const std::lock_guard lock(m_mutex);
        m_id = id;
    }

   private:
    mutable std::mutex m_mutex;
    std::optional<ItemId> m_id;
};

/**
 * @brief Finds towns, streets and house numbers in a binfile map
 *
 * Towns are found with the index of their country. A town can refer to a tile with its streets, and a street to its
 * house numbers. If it doesn't, everything around it is read.
 */
class BinfileSearch : public ItemReader {
   public:
    /** @return `nullptr` if there is no parent for the search */
    static std::unique_ptr<BinfileSearch> create(
        const MapDriver *map, const TileArchive &archive, LastTown &last_town, const MapSearchQuery &query);

    Step next() override;
    bool find(ItemId) override { return false; }
    std::span<const Point2i> coords() override { return m_reader.coords(); }
    bool attribute(enum attr_type type, std::size_t &position, Attribute &result) override {
        return m_reader.attribute(type, position, result);
    }

   private:
    const TileArchive &m_archive;
    SearchLevel m_level;
    std::string m_text; /**< Case folded */
    int m_compare_mode;
    BinfileReader m_reader;
    int m_scanned = 0; /**< Number of items since the last Step::Busy */

    /** With an index only items of the parent are read. Otherwise it is everything in an area, see m_area. */
    bool m_has_index = true;
    /** The parts of the index that are read after the current one, the last one first */
    std::vector<ItemId> m_next_parts;

    /* without an index */
    CoordRect m_area;
    CoordRect m_larger_area; /**< With all parts of the street that were found until now */
    /** The polygons of the town, an item is in the town if it is in one of them. Everything if there is none. */
    std::vector<PointList> m_boundaries;
    std::string m_street; /**< Whose house numbers are searched for */

    /** Items that were already found, or that don't match. See isKnown(). */
    std::unordered_set<std::string> m_known;
    /** How many coordinates of the current item were used by isInTown(), isKnown() continues with the next one */
    std::size_t m_used_coords = 0;

    BinfileSearch(const MapDriver *map, const TileArchive &archive, const MapSearchQuery &query);

    bool startStreets(LastTown &last_town, ItemId town);
    bool startHouseNumbers(const LastTown &last_town, ItemId street);
    /** @return `false` if the parent doesn't refer to its streets or house numbers */
    bool startIndex(BinfileReader &parent);
    bool startNextPart();
    void startArea();
    /** Get m_boundaries and the rectangle around them from the areas with the name of the town */
    std::optional<CoordRect> readBoundaries(std::string_view town, Point2i position);

    bool matches();
    bool matchesTown();
    bool matchesStreet();
    bool matchesHouseNumber();

    bool isEqual(const std::optional<Attribute> &name, int flags = 0) const;
    std::string key(enum attr_type type);
    /** @return `true` also if the item doesn't have the attribute */
    bool isKnown(enum attr_type type);
    bool isInTown();
    bool isInStreet();
};
