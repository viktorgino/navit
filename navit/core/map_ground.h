#pragma once

#include <memory>
#include <span>
#include <vector>

#include "core/coordinates.h"
#include "core/map_driver.h"
#include "core/map_set.h"
#include "point2i.h"

class PackageOutline;
struct RegionPackage;

/** The area of a package on the map, one for each of its parts. Making them takes some time, so a Map keeps them. */
using PackageOutlines = std::vector<std::shared_ptr<const PackageOutline>>;
PackageOutlines outlines_of(const RegionPackage &package);

/** @brief What is known about the ground in a part of the world, see MapGround::at() */
struct GroundPart {
    /** An outline and then its holes, each one is a closed line. In `projection_mg`. */
    using Rings = std::vector<PointList>;

    /** The packages have everything here, so nothing of the maps below them is needed */
    bool is_complete = false;
    /** There are places without any map. The ground gets the colour for that first, see Layout::noMapColor(). */
    bool has_gaps = false;
    /** Where packages know what is land and what is sea. They are filled with the colour of land, above the sea of the
     * maps below them. */
    std::vector<std::shared_ptr<const Rings>> areas;
    /** Filled like #areas: the outlines of two neighbours don't fit exactly, these cover what is left between them */
    std::vector<PointList> seams;

    /** Whether there is nothing special to draw, because one kind of map has everything */
    bool isPlain() const { return !has_gaps && areas.empty(); }
    /** @brief Whether a map is drawn below the packages, because it doesn't know where its region ends */
    bool isBelow(MapId map) const;
    /** @brief Whether an item of a map can be left out, because a package has the same place
     *  @param bounds Around the item, in `projection_mg` */
    bool isHidden(MapId map, const CoordRect &bounds) const;
    /** @brief Whether the border of a package is in a rectangle in `projection_mg` */
    bool hasBorder(const CoordRect &rect) const;

   private:
    friend class MapGround;
    std::shared_ptr<const std::vector<MapId>> m_below;
    PackageOutlines m_outlines; /**< Of the #areas */

    /** An outline and the package that it belongs to, see MapGround::m_packages */
    struct Used {
        std::size_t package;
        std::shared_ptr<const PackageOutline> outline;
    };
    std::vector<Used> m_used; /**< The packages that hide the maps below them here */
    MapSelection m_selection; /**< What this was made for */
};

/**
 * @brief Finds out where the maps know the ground, to draw it
 *
 * There are three kinds of places:
 *  - In the RegionPackage::area of a package it knows everything: where nothing is drawn there is land.
 *  - A binfile has squares of sea everywhere outside of its region, and doesn't tell where that ends. So nobody can
 *    tell what it doesn't know. It is drawn everywhere, but below the packages: its sea must not cover their land.
 *  - Outside of the packages, without such a map, nothing is known. That has a colour of its own, otherwise the sea
 *    there would look like land. It is the same if there is no map at all.
 *
 * Nothing is read from the maps for this, except whether a package has its tiles. Nothing changes after it was made,
 * so it can be used by several threads.
 */
class MapGround {
   public:
    /** Nothing is known about the maps, everything is drawn as if there was only one */
    MapGround() = default;
    /** @param maps The ones that are drawn, see MapCollection::maps() */
    explicit MapGround(std::span<const Map> maps);

    /**
     * @param area In `projection_mg`
     * @param order Level of detail of what is read there, see MapSelection
     * @param pixel The size of a pixel in units of the map. Smaller things don't matter.
     */
    GroundPart at(const CoordRect &area, int order, double pixel) const;

    /**
     * @brief Whether a tile of a package turned out to be damaged after a part was made
     *
     * Nobody knows that before the tile is read. Ask when the maps were read: if it is so, the maps below the packages
     * are needed, too. at() knows that then. This is quick, and it can only happen once for each package.
     */
    bool isOutdated(const GroundPart &part) const;

   private:
    bool m_has_maps = true;
    std::vector<Map> m_packages;
    std::shared_ptr<const std::vector<MapId>> m_below; /**< See GroundPart::isBelow() */

    static bool hasTiles(const Map &map, const PackageOutline &outline, MapSelection selection);
    static bool addSeams(GroundPart &part, const CoordRect &area, double pixel, double meter);
};
