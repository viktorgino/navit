#pragma once

#include <optional>
#include <span>
#include <vector>

#include <QColor>
#include <QPointF>
#include <QRectF>
#include <QString>

#include "core/signpost.h"
#include "glyph_text.h"
#include "map_camera.h"

using LinePoints = std::vector<QPointF>;

/**
 * @brief A street, river or railway with its name or its numbers, which are shown along the line
 *
 * A road with both is there twice, they have different places.
 */
struct StreetLine {
    QString name;     /**< Empty if this is for the numbers */
    QString numbers;  /**< Of the road, with a ';' between them */
    QString networks; /**< What kind of number each one is, see RoadShields. Can be empty. */
    RoadClass road = RoadClass::Unknown;
    int priority = 0; /**< Like TileLabel::priority */
    int textSize = 0;
    QColor color;
    QColor halo;
    LinePoints points; /**< Mercator */

    /** Whether it is another part of the same street, wherever it is */
    bool isSameStreet(const StreetLine &other) const {
        return name == other.name && numbers == other.numbers && networks == other.networks && road == other.road;
    }
};

/**
 * @brief Make long lines out of many parts
 *
 * Two parts are joined where they end at the same place. If there are more than two of them, it is the one that goes
 * straight on. A part can get another direction.
 *
 * @param tolerance How far two ends can be apart
 */
std::vector<LinePoints> join_lines(std::vector<LinePoints> parts, double tolerance);

/** Join the parts of each street, the ones of several tiles too */
std::vector<StreetLine> join_streets(std::vector<StreetLine> streets, double tolerance);

/** Get the parts of a line that are in a rectangle, without its right and upper edge */
std::vector<LinePoints> cut_line(const LinePoints &points, const QRectF &area);

/**
 * @brief Make a line that letters can follow: without tiny steps, and with round corners
 *
 * Both ends stay where they are, so that it still fits to its neighbours.
 *
 * @param pixel Size of a pixel in the units of the line
 */
LinePoints smooth_line(const LinePoints &points, double pixel);

/** @brief A rectangle at any angle, for a few letters of a name */
struct TurnedBox {
    QPointF middle;
    QPointF direction; /**< Of its longer side, with a length of 1 */
    double halfWidth = 0;
    double halfHeight = 0;

    static TurnedBox from(const QRectF &rectangle);
    /** The upright rectangle around it */
    QRectF bounds() const;
    TurnedBox grown(double margin) const { return {middle, direction, halfWidth + margin, halfHeight + margin}; }
    bool intersects(const TurnedBox &other) const;
};

/** @brief A StreetLine with what is needed to find a place on it */
class MeasuredLine {
   public:
    MeasuredLine() = default;
    explicit MeasuredLine(LinePoints points);

    const LinePoints &points() const { return m_points; }
    /** In the units of the map */
    double length() const { return m_lengths.empty() ? 0 : m_lengths.back(); }
    /** Where a point begins */
    double lengthAt(std::size_t point) const { return m_lengths[point]; }
    /** The last point that isn't behind a position */
    std::size_t pointBefore(double position) const;
    QPointF at(double position) const;
    struct Nearest {
        double position = 0; /**< From the start */
        double distance = 0; /**< From the line */
    };
    Nearest nearest(QPointF coordinate) const;

   private:
    LinePoints m_points;
    std::vector<double> m_lengths;
};

/** @brief The letters of a name on the screen */
struct PlacedText {
    struct Cluster {
        QPointF middle;    /**< On the line, which goes through the middle of the letters */
        QPointF direction; /**< To the next letter, with a length of 1 */
    };
    std::vector<Cluster> clusters; /**< One for each of the GlyphText */
    std::vector<TurnedBox> boxes;  /**< Around all of it */
    double bend = 0;               /**< The sum of all angles between two letters, in degrees */
    double sharpest = 0;           /**< The largest one of them */
    double corner = 0;             /**< The largest one of two letters that are close together */

    /** From the first letter to the last one */
    QPointF direction() const;
};

/**
 * @brief Place a name along a line
 *
 * The letters have the same size everywhere on the screen, also if the map is tilted.
 *
 * @param position Where the middle of the name is on the line, in the units of the map
 * @param backwards Whether the name is read against the direction of the line
 * @param max_bend The largest angle between two letters in degrees. It is less if the letters are connected.
 * @return Nothing if there isn't enough of the line, or if it bends too much
 */
std::optional<PlacedText> place_text(
    const GroundProjection &projection, const MeasuredLine &line, double position, const GlyphText &text,
    double text_size, bool backwards, double max_bend);
