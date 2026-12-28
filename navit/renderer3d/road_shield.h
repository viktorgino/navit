#pragma once

#include <memory>
#include <optional>
#include <vector>

#include <QColor>
#include <QHash>
#include <QJsonObject>
#include <QPainterPath>
#include <QPointF>
#include <QRectF>
#include <QRegularExpression>
#include <QString>

#include "core/signpost.h"

/** @brief How the number of a road looks like on a map */
struct ShieldStyle {
    enum class Shape {
        Rectangle, /**< With round corners */
        Hexagon,   /**< Two of its corners are on the left and on the right */
        Ellipse,
        Octagon,
        Interstate, /**< Of the United States, its upper part has the colour #top */
        Badge,      /**< Of their other national roads */
    };

    Shape shape = Shape::Rectangle;
    QColor background;
    QColor text;
    QColor border; /**< The line around it. All shields also have a thin dark edge. */
    QColor top;    /**< Only for the ones with a second colour, invalid for the others */

    bool operator==(const ShieldStyle &) const = default;
};

/** @brief One number of a road */
struct RoadShield {
    QString text;
    ShieldStyle style;

    bool operator==(const RoadShield &) const = default;
};

/**
 * @brief Knows how the numbers of roads look like in each country
 *
 * It is made from navit_road_shields.json, see docs/configuration/road_shields.rst. A road without a rule that fits
 * gets a shield that belongs to no country: a wrong one would be worse. Nothing changes it after it was loaded.
 */
class RoadShields {
   public:
    /** So many numbers of a road are shown at most */
    static constexpr int max_numbers = 3;

    /** Only with the shield without a country */
    RoadShields();
    /** @param error Why there is nothing, can be `nullptr` */
    static std::optional<RoadShields> fromJson(const QByteArray &json, QString *error = nullptr);
    /** @brief The file of the user, the one of the system or the one that is a part of the program. It is only read
     * once. Can be called by any thread. */
    static std::shared_ptr<const RoadShields> instance();

    /**
     * @brief Get the shields of a road
     *
     * @param numbers With a ';' between them. Without networks it can also be a '/' if each part is a complete number.
     * @param networks What the map says about each of them, in the same order: the kind of road in its country. Empty
     * if the map doesn't know it.
     * @param place Where the road is, in degrees. x is the longitude.
     */
    std::vector<RoadShield> find(const QString &numbers, const QString &networks, RoadClass road, QPointF place) const;

    const ShieldStyle &neutral() const { return m_neutral; }

   private:
    struct Rule {
        QRegularExpression network; /**< Without a pattern if it is for maps that don't know the networks */
        QRegularExpression number;  /**< Without one for all numbers */
        std::vector<RoadClass> roads;
        std::vector<QRectF> areas; /**< The road has to be in one of them, if there are any */
        ShieldStyle style;
        bool only_number = false; /**< Only what begins with the first digit is on the shield */
    };
    ShieldStyle m_neutral;
    std::vector<Rule> m_rules;

    RoadShield shieldOf(const QString &number, const QString &network, RoadClass road, QPointF place) const;
};

/** Get the shape of a shield with a size, its upper left corner is at (0, 0)
 * @param top Only its upper part, for ShieldStyle::top */
QPainterPath shield_path(ShieldStyle::Shape shape, QSizeF size, bool top = false);
/** The size that a shield needs for a text with a size */
QSizeF shield_size(ShieldStyle::Shape shape, QSizeF text);
/** How far the middle of the text is below the middle of the shield, as a part of its height */
double shield_text_offset(ShieldStyle::Shape shape);
