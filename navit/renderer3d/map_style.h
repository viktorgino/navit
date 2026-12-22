#pragma once

#include <memory>
#include <unordered_set>
#include <vector>

#include <QColor>
#include <QString>

#include "config_loader_layout.h"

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
        QString icon; /**< File of an icon, may contain "%s" */
        int iconSize = 0;

        bool operator==(const Element &) const = default;
    };
    struct Group {
        int orderMin = 0;
        int orderMax = 0;
        std::vector<item_type> types;
        std::vector<Element> elements;

        bool operator==(const Group &) const = default;
    };

    QColor background;
    int undergroundAlpha = 255;
    std::vector<Group> groups; /**< The first one is at the bottom */

    bool operator==(const MapStyle &) const = default;

    static std::shared_ptr<const MapStyle> fromLayout(Layout &layout);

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
