#pragma once
#include <algorithm>
#include <atomic>
#include <memory>
#include <vector>

#include <QColor>
#include <QHash>
#include <QString>
#include <QVector>

#include "core/item_type.h"
#include "coord.h"
#include "point.h"
#include "point2i.h"

/**
 * @file
 * A layout as it is read from navit_layout_*.json by ConfigLoader.
 *
 * Everything is a plain value that belongs to what contains it: a layout owns its layers and cursors, these own their
 * item graphs, and so on. Pointers to the parts are valid as long as the layout exists and isn't changed.
 *
 * describe() of a class lists the properties of its JSON object, and configName is how messages about the file call
 * it, see ConfigLoader.
 */

enum class LayoutElementType { Point, Polyline, Polygon, Circle, Text, Icon, Image, Arrows, Spikes };

/** In JSON this is a text like "3", "-10", "3-" or "0-18" */
class LayoutRange {
   public:
    int &getMin() { return m_min; }
    int &getMax() { return m_max; }

   private:
    int m_min = 0;
    int m_max = 32767;
};

/** @brief How the items of an item graph are drawn. There is one class for each type. */
class LayoutItemGraphElement {
   public:
    explicit LayoutItemGraphElement(LayoutElementType type) : m_type(type) {}
    LayoutItemGraphElement(const LayoutItemGraphElement &) = delete;
    LayoutItemGraphElement &operator=(const LayoutItemGraphElement &) = delete;
    virtual ~LayoutItemGraphElement() = default;

    LayoutElementType getType() { return m_type; }
    QColor &getColor() { return m_color; }
    int &getOneway() { return m_oneway; }
    int &getTextSize() { return m_text_size; }
    const QVector<Point2i> &getCoords() const { return m_coords; }

    static constexpr const char *configName = "LayoutItemGraphElement";
    template <class Fields>
    void describe(Fields &f) {
        f.optional("color", m_color);
        f.optional("oneway", m_oneway);
        f.optional("text_size", m_text_size);
        f.optional("coords", m_coords);
    }

   private:
    LayoutElementType m_type = LayoutElementType::Point;
    QColor m_color;
    int m_oneway = 0;
    int m_text_size = 0;
    QVector<Point2i> m_coords;
};

class LayoutSpikes : public LayoutItemGraphElement {
   public:
    using LayoutItemGraphElement::LayoutItemGraphElement;
    int &getWidth() { return m_width; }
    int &getDistance() { return m_distance; }

    static constexpr const char *configName = "LayoutSpikes";
    template <class Fields>
    void describe(Fields &f) {
        f.optional("width", m_width);
        f.optional("distance", m_distance);
        LayoutItemGraphElement::describe(f);
    }

   private:
    int m_width = 0;
    int m_distance = 0;
};

class LayoutArrows : public LayoutItemGraphElement {
   public:
    using LayoutItemGraphElement::LayoutItemGraphElement;
    int &getWidth() { return m_width; }

    static constexpr const char *configName = "LayoutArrows";
    template <class Fields>
    void describe(Fields &f) {
        f.optional("width", m_width);
        LayoutItemGraphElement::describe(f);
    }

   private:
    int m_width = 0;
};

class LayoutIcon : public LayoutItemGraphElement {
   public:
    using LayoutItemGraphElement::LayoutItemGraphElement;
    /** A file, empty for the pin of the kind of place, see place_pins.h */
    QString &getSrc() { return m_src; }
    int &getW() { return m_w; }
    int &getH() { return m_h; }
    int &getX() { return m_x; }
    int &getY() { return m_y; }
    int &getRotation() { return m_rotation; }
    /** Whether items of a type are drawn with the pin for their kind of place */
    bool isPin(ItemType type) const { return m_src.isEmpty() && !type.isCustomPoi(); }

    static constexpr const char *configName = "LayoutIcon";
    template <class Fields>
    void describe(Fields &f) {
        f.optional("src", m_src);
        f.optional("w", m_w);
        f.optional("h", m_h);
        f.optional("x", m_x);
        f.optional("y", m_y);
        f.optional("rotation", m_rotation);
        LayoutItemGraphElement::describe(f);
    }

   private:
    QString m_src;
    int m_w = 0;
    int m_h = 0;
    int m_x = 0;
    int m_y = 0;
    int m_rotation = 0;
};

class LayoutCircle : public LayoutItemGraphElement {
   public:
    using LayoutItemGraphElement::LayoutItemGraphElement;
    int &getRadius() { return m_radius; }
    int &getWidth() { return m_width; }
    QColor &getBackgroundColor() { return m_background_color; }

    static constexpr const char *configName = "LayoutCircle";
    template <class Fields>
    void describe(Fields &f) {
        f.required("radius", m_radius);
        f.optional("width", m_width);
        f.optional("background_color", m_background_color);
        LayoutItemGraphElement::describe(f);
    }

   private:
    int m_radius = 0;
    int m_width = 0;
    QColor m_background_color = Qt::white; /**< Colour of the outline of the text */
};

class LayoutText : public LayoutItemGraphElement {
   public:
    using LayoutItemGraphElement::LayoutItemGraphElement;
    QColor &getBackgroundColor() { return m_background_color; }

    static constexpr const char *configName = "LayoutText";
    template <class Fields>
    void describe(Fields &f) {
        f.optional("background_color", m_background_color);
        LayoutItemGraphElement::describe(f);
    }

   private:
    QColor m_background_color = Qt::white; /**< Colour of the outline of the text */
};

class LayoutPolyline : public LayoutItemGraphElement {
   public:
    using LayoutItemGraphElement::LayoutItemGraphElement;
    int &getWidth() { return m_width; }
    QVector<int> &getDash() { return m_dash; }
    int &getOffset() { return m_offset; }
    int &getDirected() { return m_directed; }
    int &getRadius() { return m_radius; }

    static constexpr const char *configName = "LayoutPolyline";
    template <class Fields>
    void describe(Fields &f) {
        f.optional("width", m_width);
        f.optional("dash", m_dash);
        f.optional("offset", m_offset);
        f.optional("directed", m_directed);
        f.optional("radius", m_radius);
        LayoutItemGraphElement::describe(f);
    }

   private:
    int m_width = 0;
    QVector<int> m_dash; /**< In JSON this is a text like "4,8" */
    int m_offset = 0;
    int m_directed = 0;
    int m_radius = 0;
};

class LayoutPolygon : public LayoutItemGraphElement {
   public:
    using LayoutItemGraphElement::LayoutItemGraphElement;
    QString &getSrc() { return m_src; }
    int &getW() { return m_w; }
    int &getH() { return m_h; }
    int &getX() { return m_x; }
    int &getY() { return m_y; }
    int &getRotation() { return m_rotation; }

    static constexpr const char *configName = "LayoutPolygon";
    template <class Fields>
    void describe(Fields &f) {
        f.optional("src", m_src);
        f.optional("w", m_w);
        f.optional("h", m_h);
        f.optional("x", m_x);
        f.optional("y", m_y);
        f.optional("rotation", m_rotation);
        LayoutItemGraphElement::describe(f);
    }

   private:
    QString m_src;
    int m_w = 0;
    int m_h = 0;
    int m_x = 0;
    int m_y = 0;
    int m_rotation = 0;
};

class LayoutImage : public LayoutItemGraphElement {
   public:
    using LayoutItemGraphElement::LayoutItemGraphElement;

    static constexpr const char *configName = "LayoutImage";
};

/** @brief The elements that items of some types are drawn with */
class LayoutItemGraph {
   public:
    QVector<item_type> &getItemTypes() { return m_item_types; }
    LayoutRange *getOrder() { return &m_order; }
    LayoutRange *getSpeedRange() { return &m_speed_range; }
    LayoutRange *getAngleRange() { return &m_angle_range; }
    LayoutRange *getSequenceRange() { return &m_sequence_range; }
    const std::vector<std::unique_ptr<LayoutItemGraphElement>> &getElements() const { return m_elements; }

    static constexpr const char *configName = "LayoutItemGraph";
    template <class Fields>
    void describe(Fields &f) {
        f.optional("item_types", m_item_types);
        f.optional("order", m_order);
        f.optional("speed_range", m_speed_range);
        f.optional("angle_range", m_angle_range);
        f.optional("sequence_range", m_sequence_range);
        f.optional("elements", m_elements);
    }

   private:
    QVector<item_type> m_item_types; /**< In JSON this is a text like "street_1_city,street_2_city" */
    LayoutRange m_order;
    LayoutRange m_speed_range;
    LayoutRange m_angle_range;
    LayoutRange m_sequence_range;
    std::vector<std::unique_ptr<LayoutItemGraphElement>> m_elements;
};

class LayoutCursor {
   public:
    int &getW() { return m_w; }
    int &getH() { return m_h; }
    std::vector<LayoutItemGraph> &getItemgra() { return m_itemgra; }
    QString &getName() { return m_name; }
    int &getInterval() { return m_interval; }
    LayoutRange *getSequenceRange() { return &m_sequence_range; }

    static constexpr const char *configName = "LayoutCursor";
    template <class Fields>
    void describe(Fields &f) {
        f.required("w", m_w);
        f.required("h", m_h);
        f.optional("itemgra", m_itemgra);
        f.optional("name", m_name);
        f.optional("interval", m_interval);
        f.optional("sequence_range", m_sequence_range);
    }

   private:
    int m_w = 0;
    int m_h = 0;
    std::vector<LayoutItemGraph> m_itemgra;
    QString m_name;
    int m_interval = 0;
    LayoutRange m_sequence_range;
};

class LayoutLayer {
   public:
    QString getEnabled() const { return m_enabled; }
    /** Layers that aren't enabled are loaded, but not drawn */
    void setEnabled(const QString &enabled) {
        m_enabled = enabled;
        setActive(enabled != "no" && enabled != "0" && enabled != "false");
    }
    QString &getName() { return m_name; }
    QString &getDetails() { return m_details; }
    LayoutRange *getOrder() { return &m_order; }
    QString &getRef() { return m_ref; }
    /** Can be used from any thread */
    int getActive() const { return m_active; }
    void setActive(int active) { m_active = active; }
    std::vector<LayoutItemGraph> &getItemgraphs() { return m_itemgraphs; }

    static constexpr const char *configName = "LayoutLayer";
    template <class Fields>
    void describe(Fields &f) {
        if (f.optional("enabled", m_enabled)) setEnabled(m_enabled);
        f.optional("name", m_name);
        f.optional("details", m_details);
        f.optional("order", m_order);
        f.optional("ref", m_ref);
        if (int active = m_active; f.optional("active", active)) setActive(active);
        f.optional("itemgraphs", m_itemgraphs);
    }

   private:
    QString m_enabled;
    QString m_name;
    QString m_details;
    LayoutRange m_order;
    QString m_ref;
    std::atomic<int> m_active = 1; /**< Because of this a layer can't be copied or moved */
    std::vector<LayoutItemGraph> m_itemgraphs;
};

class Layout {
   public:
    QString &getName() { return m_name; }
    int &getActive() { return m_active; }
    QColor &getColor() { return m_color; }
    /** Whether light text would be needed on the background. The same as NavitController::isDark(). */
    bool isDark() const { return m_color.isValid() && m_color.lightnessF() < 0.5; }
    /** The ones that are different from the usual ones, see PinColors */
    const QHash<QString, QColor> &getPinColors() const { return m_pin_colors; }
    /** Of buildings with their height: "roof" and "wall". What isn't there has the usual colour, see BuildingColors. */
    const QHash<QString, QColor> &getBuildingColors() const { return m_building_colors; }
    /** The colour for places that no map has, always a valid one */
    QColor noMapColor() const { return m_no_map_color.isValid() ? m_no_map_color : defaultNoMapColor(m_color); }
    /** @brief A grey that is neither like the land of a layout nor like the usual colours of water and of streets */
    static QColor defaultNoMapColor(const QColor &land);
    QString &getFont() { return m_font; }
    QString &getDaylayout() { return m_daylayout; }
    QString &getNightlayout() { return m_nightlayout; }
    int &getIconW() { return m_icon_w; }
    int &getIconH() { return m_icon_h; }
    /** The width of an icon, which can have its own */
    int iconSize(LayoutIcon &icon) const { return icon.getW() > 0 ? icon.getW() : std::max(m_icon_w, 16); }
    int &getUndergroundAlpha() { return m_underground_alpha; }
    std::vector<LayoutCursor> &getCursors() { return m_cursors; }
    std::vector<LayoutLayer> &getLayers() { return m_layers; }

    static constexpr const char *configName = "Layout";
    template <class Fields>
    void describe(Fields &f) {
        f.required("name", m_name);
        f.optional("active", m_active);
        f.optional("color", m_color);
        f.optional("no_map_color", m_no_map_color);
        f.optional("pin_colors", m_pin_colors);
        f.optional("building_colors", m_building_colors);
        f.optional("font", m_font);
        f.optional("daylayout", m_daylayout);
        f.optional("nightlayout", m_nightlayout);
        f.optional("icon_w", m_icon_w);
        f.optional("icon_h", m_icon_h);
        f.optional("underground_alpha", m_underground_alpha);
        f.optional("cursors", m_cursors);
        f.optional("layers", m_layers);
    }

   private:
    QString m_name;
    int m_active = 0; /**< Is used if there is no "default_layout" */
    QColor m_color;
    QColor m_no_map_color;
    QHash<QString, QColor> m_pin_colors;
    QHash<QString, QColor> m_building_colors;
    QString m_font;
    QString m_daylayout;
    QString m_nightlayout;
    int m_icon_w = 0;
    int m_icon_h = 0;
    int m_underground_alpha = 0;
    std::vector<LayoutCursor> m_cursors;
    std::vector<LayoutLayer> m_layers;
};

inline QColor Layout::defaultNoMapColor(const QColor &land) {
    /* a layout without a colour has black land */
    const int lightness = land.isValid() ? qGray(land.rgb()) : 0;
    const int grey = lightness > 110 ? lightness * 3 / 4 : lightness + 34;
    return {grey, grey, grey};
}
