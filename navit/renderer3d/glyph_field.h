#pragma once

#include <memory>

#include <QByteArray>
#include <QPainterPath>
#include <QPointF>

/**
 * @brief A letter or another shape as the distance of each pixel from its edge
 *
 * The edge is sharp in any size and at any angle, unlike the one of a picture of the shape. An outline around it only
 * needs another distance. It is made for the size #em, but can be drawn in any other one.
 */
struct GlyphField {
    static constexpr int em = 40;   /**< Size of the text in pixels of the field */
    static constexpr int reach = 8; /**< The largest distance from the edge that can be told, in the same pixels */

    quint64 id = 0; /**< Every field has another one */
    int width = 0;  /**< 0 for a space */
    int height = 0;
    QPointF corner;    /**< Of the first pixel, relative to the origin of the shape. y points down. */
    QByteArray pixels; /**< One byte for each: 0 is #reach outside, 255 inside, and the edge is in the middle */

    bool isEmpty() const { return width <= 0; }

    /** @param path In pixels of the field. Everything is inside that is by the rule Qt::WindingFill. */
    static std::shared_ptr<const GlyphField> create(const QPainterPath &path);
};
