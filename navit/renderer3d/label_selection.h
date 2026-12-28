#pragma once

#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

#include <QPointF>
#include <QRectF>
#include <QString>

#include "glyph_text.h"
#include "line_label.h"
#include "map_camera.h"
#include "road_shield.h"
#include "tile_builder.h"

/**
 * @file
 * @brief Chooses the labels that are shown on the map, and their places
 *
 * All of this is only calculated from its arguments, so that it can be done by another thread, and by a test with its
 * own clock.
 */

/** @brief The places on the screen that are taken */
class LabelSpace {
   public:
    bool isFree(const TurnedBox &box) const { return isFree(box, box.bounds()); }
    bool isFree(const QRectF &box) const { return isFree(TurnedBox::from(box), box); }
    bool areFree(std::span<const TurnedBox> boxes) const;
    void take(const TurnedBox &box) { take(box, box.bounds()); }
    void take(const QRectF &box) { take(TurnedBox::from(box), box); }

   private:
    struct Taken {
        TurnedBox box;
        QRectF bounds;
    };
    std::unordered_map<int, std::vector<Taken>> m_cells; /**< By the squares of a grid */

    bool isFree(const TurnedBox &box, const QRectF &bounds) const;
    void take(const TurnedBox &box, const QRectF &bounds);
};

/** @brief What the letters of the numbers of a road need on the screen, side by side */
struct ShieldGroup {
    static constexpr double text_size = 12;
    static constexpr double gap = 3; /**< Between two of them */
    /** Of the line around a shield, and of the dark edge outside of it */
    static constexpr double border = 1.2, edge = 0.8;

    struct Shield {
        std::shared_ptr<const GlyphText> text;
        std::shared_ptr<const GlyphField> shape;
        std::shared_ptr<const GlyphField> top; /**< `nullptr` if it only has one colour */
        ShieldStyle style;
        QSizeF size; /**< Without its border */
    };
    std::vector<Shield> shields;
    QSizeF size; /**< With everything */
};

/** @brief A street in all visible tiles */
struct NamedLine {
    StreetLine street; /**< Without its points */
    MeasuredLine line;
    QRectF bounds;
    std::vector<RoadShield> shields; /**< At most RoadShields::max_numbers, only if it is for the numbers */

    bool isRoadNumber() const { return !shields.empty(); }
    /** The same one for all parts of a street */
    const QString &text() const { return street.name.isEmpty() ? street.numbers : street.name; }
};

/** @brief All streets of the visible tiles, the most important ones first. Nothing changes it later. */
struct StreetNetwork {
    std::vector<NamedLine> lines;

    static std::shared_ptr<const StreetNetwork> create(
        std::vector<StreetLine> streets, double tolerance, const RoadShields &shields);
};

/** The visible tiles with their labels, they exist for as long as this */
struct LabelSource {
    struct Tile {
        std::shared_ptr<const TileMeshData> data;
        std::vector<TileKey> above; /**< The tiles that hide a part of this one */

        bool isHidden(QPointF coordinate) const;
    };
    std::vector<Tile> tiles;

    std::vector<const TileLabel *> labels() const;
    std::vector<StreetLine> streets() const;
    /** How far apart the ends of a street can be at the border of two tiles */
    double tolerance() const;
};

/** Finds out what to show, see selectLabels() */
struct LabelRequest {
    /** A label with an icon or of a town that is shown now, or that waits outside of the screen */
    struct Shown {
        QString text;
        QPointF coordinate;
        bool onlyIcon = false;
        bool isArea = false; /**< See is_area_name() */
    };
    struct ShownStreet {
        int id = 0;
        std::shared_ptr<const StreetNetwork> network; /**< Where its line is from */
        const NamedLine *line = nullptr;
        QPointF coordinate; /**< The middle of the name */
        bool backwards = false;
    };
    /** Something that has just disappeared. It doesn't come back at once, the map would flicker. */
    struct Hidden {
        QString text;
        QString icon;
        QPointF coordinate;
        bool onlyText = false; /**< Its icon is still there */
        bool isArea = false;   /**< See is_area_name() */
        double until = 0;      /**< In seconds, see #now */
    };

    MapCamera camera;
    /** Where the camera will be soon if it moves, see camera_ahead(). What would be gone by then isn't added. */
    std::optional<MapCamera> ahead;
    LabelSource source;
    std::vector<Shown> labels;
    int maxLabels = 150; /**< Without the streets */

    /** Without it there are no streets along their lines, but labels for them like for all other places */
    std::shared_ptr<const StreetNetwork> network;
    std::vector<ShownStreet> streets;
    std::vector<QRectF> obstacles; /**< Where nothing can be, like on the vehicle */

    std::vector<Hidden> hidden;
    double now = 0;
};

/** What is shown, in the order of its importance */
struct LabelChoice {
    struct Label {
        const TileLabel *label = nullptr;
        bool onlyIcon = false; /**< There is no space for its text */
        int rank = 0;          /**< The first one of all is 0 */
    };
    struct Street {
        int id = 0; /**< The one of LabelRequest::ShownStreet, 0 if it is a new one */
        const NamedLine *line = nullptr;
        double position = 0; /**< In the units of the map from the start of the line */
        bool backwards = false;
        std::shared_ptr<const GlyphText> text;
        std::shared_ptr<const ShieldGroup> shields;
        int rank = 0;
    };
    LabelSource source; /**< Has the labels */
    std::shared_ptr<const StreetNetwork> network;
    std::vector<Label> labels;
    std::vector<Street> streets;
    /** Something would be there if it hadn't just disappeared, or if the map didn't move */
    bool isWaiting = false;
};

/** @brief Makes the letters and shields, and keeps them. Only for one thread at a time. */
class LabelShapes {
   public:
    explicit LabelShapes(QString family = {}) : m_shaper(std::move(family)) {}

    std::shared_ptr<const GlyphText> name(const QString &text) { return m_shaper.shape(text); }
    std::shared_ptr<const ShieldGroup> shields(const std::vector<RoadShield> &shields);
    const GlyphShaper &shaper() const { return m_shaper; }

   private:
    GlyphShaper m_shaper;
    /** By their kind and size. There are only a few, because the width has steps. */
    std::unordered_map<quint64, std::shared_ptr<const GlyphField>> m_shapes;

    std::shared_ptr<const GlyphField> shape(ShieldStyle::Shape shape, QSize size, bool top);
};

/** The size of a text on the screen that is drawn by Qt */
QSizeF label_text_size(const QString &text, int pixels);
/** The place a label takes on the screen, relative to its position */
QRectF label_box(const TileLabel &label, bool only_icon);

/** Whether it is the same label, which can have a slightly different place in a tile with another zoom level
 * @param tolerance In the units of the map */
bool is_same_place(QPointF a, QPointF b, double tolerance);
/** Pixels between two places of the same label in different tiles, and between two that somebody could take for it */
inline constexpr double same_place = 4, near_place = 110;
/** @brief Whether this is the name of a park or something else with an area
 *
 * Each tile has it in the middle of its own part, so that the same name can be anywhere on the screen after another
 * tile is shown. */
bool is_area_name(const TileLabel &label);
/** Whether a label, or only its text, has disappeared so recently that it can't come back yet */
bool is_hidden_label(
    const std::vector<LabelRequest::Hidden> &hidden, const TileLabel &label, bool only_text, double resolution,
    double now);

/** What is added to the map should be there for so many seconds at least */
inline constexpr double ahead_time = 1.5;
/**
 * @brief Get the camera after #ahead_time if it goes on like now
 *
 * Not further than a part of the screen, there would be nothing on it otherwise while somebody moves the map quickly.
 *
 * @param before The camera some time ago
 * @param seconds The time since then
 * @return Nothing if it doesn't move, or if it has jumped to another place
 */
std::optional<MapCamera> camera_ahead(const MapCamera &before, const MapCamera &now, double seconds);

/**
 * @brief Choose the labels that can be shown without overlapping each other
 *
 * A pin still says what is there if its name doesn't fit. Two important places show both of their pins instead of
 * one of them with its name. Only places of a minor rank aren't there at all without their names. The names of
 * towns come first, then a limited number of important pins, then the names of streets and the rest.
 *
 * @param labels The most important ones first
 * @param shapes Only needed for the streets along their lines
 */
LabelChoice select_labels(
    const LabelRequest &request, const std::vector<const TileLabel *> &labels, LabelShapes *shapes = nullptr);

/** The labels of the request, the most important ones first. What is shown already is preferred. */
std::vector<const TileLabel *> sort_labels(const LabelRequest &request);

/** @brief Where the numbers of a road are, or its name */
struct PlacedStreet {
    PlacedText text;              /**< Empty for a road number */
    QPointF middle;               /**< On the road */
    std::vector<TurnedBox> boxes; /**< All of the space that it takes */
};
/**
 * @brief Place a name or the numbers of a road on the screen
 *
 * @param position Is changed if the name would end behind the end of the street
 * @param max_bend See place_text()
 * @return Nothing if there isn't enough of the street, or if it bends too much
 */
std::optional<PlacedStreet> place_street(
    const GroundProjection &projection, const NamedLine &line, double &position, bool backwards, const GlyphText *text,
    const ShieldGroup *shields, double max_bend);

/** Streets that are further away than this aren't written on, there would be too many of them near the horizon */
double max_street_depth(const MapCamera &camera);
/** The largest angle between two letters of a name in degrees, a bit more for one that is there already */
inline constexpr double max_new_bend = 22, max_shown_bend = 30;
/** The same for letters that are close together, a name isn't written around the corner of a street */
inline constexpr double max_new_corner = 45;
