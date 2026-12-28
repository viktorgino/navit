#pragma once

#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <QColor>
#include <QString>

#include "config_loader_layout.h"

/** Of buildings with their height. The walls get darker the more they are turned away from the light. */
struct BuildingColors {
    QColor roof;
    QColor wall;
    /** Of the ground below them. The ones that are far away have no height, and this colour. */
    QColor plan;

    bool operator==(const BuildingColors &) const = default;

    /** The usual ones for the day or for the night */
    static BuildingColors usual(bool is_dark) {
        const QColor color = is_dark ? QColor(0x4a, 0x50, 0x5c) : QColor(0xe8, 0xe6, 0xe1);
        return {.roof = color, .wall = color, .plan = color};
    }
};

/**
 * @brief The parts of a layout that are needed to build tiles
 *
 * This is a copy, so that it can be used by other threads and doesn't change while a tile is built.
 */
struct MapStyle {
    struct Element {
        LayoutElementType type = LayoutElementType::Point;
        QColor color;
        QColor halo;          /**< Outline of texts */
        float width = 0;      /**< In pixels */
        float dash = 0;       /**< Length of a dash in pixels, 0 for a solid line */
        float gap = 0;        /**< Space between two dashes */
        float dashOffset = 0; /**< Where to start within the first dash */
        bool oneway = false;  /**< Only for one-way streets */
        int textSize = 0;     /**< In pixels, 0 for no text */
        int radius = 0;
        QString icon; /**< File of an icon, may contain "%s". Empty for a pin, see MapStyle::pins. */
        int iconSize = 0;

        bool operator==(const Element &) const = default;
    };
    struct Group {
        int orderMin = 0;
        int orderMax = 0;
        std::vector<item_type> types;
        std::vector<Element> elements;

        bool operator==(const Group &) const = default;
        bool isVisible(int order) const { return order >= orderMin && order <= orderMax; }
    };

    /** How a kind of place is shown, see place_pins.h */
    struct Pin {
        QString url;
        bool is_small = false;

        bool operator==(const Pin &) const = default;
    };

    QColor background; /**< Of land */
    QColor noMap;      /**< For places that no map has, see MapGround */
    /** They aren't a part of the tiles, the same ones can be drawn with others */
    BuildingColors buildings;
    int undergroundAlpha = 255;
    std::vector<Group> groups; /**< The first one is at the bottom */
    /** Of all types that have one with this layout, in its colours */
    std::unordered_map<int, Pin> pins;

    bool operator==(const MapStyle &) const = default;

    static std::shared_ptr<const MapStyle> fromLayout(Layout &layout);

    /** How many of the #groups there are up to the last one with the sea, 0 if it isn't drawn */
    std::size_t groupsUpToSea(int order) const;
    /** The types of items that can be seen with a level of detail */
    std::unordered_set<int> visibleTypes(int lod) const;
    /** Width of the widest line in pixels */
    float maxWidth(int lod) const;
    /** Whether light text would be needed on the background. The same as NavitController::isDark(). */
    bool isDark() const { return background.isValid() && background.lightnessF() < 0.5; }

    /**
     * @brief Get the file for the name of an icon. Vector graphics are preferred.
     *
     * @return An empty string if there is no such icon
     */
    static QString iconFile(const QString &name);
};
