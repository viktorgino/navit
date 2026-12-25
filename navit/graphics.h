/**
 * Navit, a modular navigation system.
 * Copyright (C) 2005-2008 Navit Team
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Library General Public License
 * version 2 as published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Library General Public License for more details.
 *
 * You should have received a copy of the GNU Library General Public
 * License along with this program; if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA  02110-1301, USA.
 */

/** @file
 *
 * @brief Exported functions / structures for the graphics subsystem.
 */

#pragma once
#include <array>
#include <memory>
#include <optional>
#include <unordered_map>
#include <cassert>
#include <span>
#include <vector>

#include <QObject>
#include <QDebug>
#include <QString>

#include "NavitInterfaces.h"
#include "config_loader_layout.h"
#include "point2i.h"
#include "core/item_type.h"
#include "core/map_set.h"
#include "core/map_transform.h"
#include "graphics_polygons.h"

// #include <geos.h>

#include "coord.h"
#include "point.h"

using DisplayitemPolyHoles = std::vector<PointList>;

struct point;
struct container;
struct graphics_font;
struct graphics_image;
struct display_list;

/* This enum must be synchronized with the constants in NavitGraphics.java. */

struct graphics_keyboard_priv;

/**
 * Describes an instance of the native on-screen keyboard or other input method.
 */
struct graphics_keyboard {
    int w; /**< The width of the area obscured by the keyboard (-1 for full width) */
    int h; /**< The height of the area obscured by the keyboard (-1 for full height) */
    /* TODO mode is currently a copy of the respective value in the internal GUI and uses the same values.
     * This may need to be changed to something with globally available enum, possibly with revised values.
     * The Android implementation (the first to support a native on-screen keyboard) does not use this field
     * due to limitations of the platform. */
    int mode;                                /**< Mode flags for the keyboard */
    char *lang;                              /**< The preferred language for text input, may be {@code nullptr}. */
    struct graphics_keyboard_priv *gra_priv; /**< Private data determined by the graphics plugin. The
                                              *   graphics plugin is responsible for its management. If it
                                              *   uses this member, it must free the associated data in
                                              *   its {@code hide_native_keyboard} method. */
};

/** Magic value for unset/unspecified width/height. */
inline constexpr int IMAGE_W_H_UNSET = -1;

/** @brief What the path of an image says about it, see Graphics::image_new_scaled_rotated() */
struct ImagePath {
    QString name;                /**< The path without the size and the extension */
    int width = IMAGE_W_H_UNSET; /**< Of a name that ends with the size, like `name_48_32.png` */
    int height = IMAGE_W_H_UNSET;

    static ImagePath parse(const QString &path);
};

/** @brief The functions to be implemented by graphics plugins.
 *
 * This struct lists the functions that Navit graphics plugins must implement.
 * The plugin must supply its list of function implementations from its plugin_init() function.
 * @see graphics_gtk_drawing_area#plugin_init()
 * @see graphics_android#plugin_init()
 */

struct graphics_font {
    std::unique_ptr<NavitGraphicsFontInterface> priv;
};

struct graphics_image {
    std::unique_ptr<NavitGraphicsImageInterface> priv;
    int width = 0;
    int height = 0;
    struct point hot{};
};

struct graphics_data_image {
    void *data;
    int size;
};

/**
 * @brief graphics display item structure
 *
 * An item of the map together with its (untransformed) coordinates, as it is passed to the drawing routines.
 */
struct displayitem {
    ItemRef item;
    QString label;
    QString icon_src;           /**< Icon of a custom POI */
    DisplayitemPolyHoles holes; /**< Polygons to cut out of the area described by `coords` */
    int z_order = 0;
    int flags = 0;
    bool is_below = false; /**< Its map is drawn below the packages, see MapGround */
    bool muted = false;    /**< Drawn with less colour, something of the same type is more important */
    PointList coords;
    std::optional<CutBorder> border; /**< Where the border of the area is if this is only a part of it */
};

/* prototypes */
struct displaylist;
struct displaylist_handle;
struct graphics_font;
struct graphics_image;
struct itemgra;
struct layout;
struct point;
struct point_rect;

class Graphics;
struct PlacePin;

/**
 * @brief Colours and styles to draw with
 *
 * Each context has its own state, which isn't affected by other contexts of the same graphics.
 */
class GraphicsContext {
   public:
    explicit GraphicsContext(Graphics &graphics);
    void set_foreground(const QColor &c);
    void set_background(const QColor &c);
    void set_texture(const graphics_image *img);
    void set_linewidth(int width);
    void set_dashes(int width, int offset, QVector<int> &dashes);

    NavitGraphicsContextInterface &get_context_interface();

   private:
    Graphics &m_graphics;
    std::unique_ptr<NavitGraphicsContextInterface> m_contextInterface;
};

struct display_context {
    Graphics *gra = nullptr;
    LayoutItemGraphElement *element = nullptr;
    std::unique_ptr<GraphicsContext> gc;
    std::unique_ptr<GraphicsContext> gc_background;
    const graphics_image *img = nullptr; /**< Owned by the image cache of the graphics */
    enum projection pro {};
    int mindist = 0;
    const Transform *trans = nullptr;
    enum item_type type {};
    /** Of the kinds of places that have a pin in this picture. Their names are beside it. */
    std::unordered_map<int, int> pin_radius;
};

/**
 * @brief clip a polygon inside a rectangle
 *
 * @param[in] r rectangle to clip into
 * @param[in] in points of the polygon
 * @param[out] out receives the clipped polygon, empty if it is completely outside. Must not be the storage of `in`.
 */
void graphics_clip_polygon(const struct point_rect &r, std::span<const Point2i> in, PointList &out);

class Graphics : public QObject {
    Q_OBJECT
   public:
    Graphics(NavitInterface &navit, NavitGraphicsFactory &factory, QObject *parent = nullptr);
    Graphics(
        NavitInterface &navit, Graphics &parent_graphics, point *p, int w, int h, int wraparound,
        QObject *parent = nullptr);
    ~Graphics() override;
    NavitGraphicsFactory &get_factory();
    NavitGraphicsInterface &get_graphics_interface();
    NavitInterface &get_navit_interface();

    void set_rect(struct point_rect *pr);
    void overlay_resize(struct point *p, int w, int h, int wraparound);
    void gc_init();
    void init();

    std::unique_ptr<graphics_font> font_new(int size, int flags);
    std::unique_ptr<graphics_font> named_font_new(const QString &font, int size, int flags);
    /* Images are owned by a cache that is shared with the overlays */
    const graphics_image *image_new_scaled(QString &path, int w, int h);
    const graphics_image *image_new_scaled_rotated(QString &path, int w, int h, int rotate);
    const graphics_image *image_new(QString &path);
    const graphics_image *pin_image(const PlacePin &pin, int size);
    /** @param is_map Whether the map is drawn, so that predraw() has to be emitted */
    void draw_mode(DrawMode mode, bool is_map = false);
    void draw_lines(GraphicsContext *gc, std::span<const Point2i> p);
    void draw_circle(GraphicsContext *gc, Point2i p, int r);
    void draw_rectangle(GraphicsContext *gc, Point2i p, int w, int h);
    void draw_rectangle_rounded(GraphicsContext *gc, struct point *plu, int w, int h, int r, int fill);
    void draw_text(
        GraphicsContext *gc1, GraphicsContext *gc2, graphics_font *font, QString &text, Point2i p, int dx, int dy);
    void draw_polygon(GraphicsContext *gc, std::span<const Point2i> pin);
    void get_text_bbox(graphics_font *font, QString &text, int dx, int dy, struct point *ret, int estimate);
    void overlay_disable(int disable);
    int is_disabled();
    void draw_image(GraphicsContext *gc, struct point *p, const graphics_image *img);
    void draw_image_warp(GraphicsContext *gc, Point2i p, const graphics_image *img);
    int draw_drag(struct point *p);
    void background_gc(GraphicsContext *gc);
    static QString icon_path(QString icon);
    QString texture_path(QString &texture);
    void draw_itemgra(LayoutItemGraph *itemGraph, const Transform &t, char *label);

    void display_draw_arrow(
        Point2i p, navit_float dx, navit_float dy, navit_float width, display_context *dc, int filled);

    int show_native_keyboard(struct graphics_keyboard *kbd);
    int hide_native_keyboard(struct graphics_keyboard *kbd);
    void draw_polygon_clipped(GraphicsContext *gc, std::span<const Point2i> pin);
    void draw_polyline_clipped(GraphicsContext *gc, std::span<const Point2i> pa, std::span<const int> widths, int poly);
    navit_float get_dpi();
    int dpi_scale(int p);
    Point2i dpi_scale_point(Point2i p);
    struct point dpi_scale_point(const struct point *p);
    void label_line(
        GraphicsContext *fg, GraphicsContext *bg, graphics_font *font, std::span<const Point2i> points, QString &label);

    void set_layout(Layout *layout);
    void draw_background();
    /** @brief Fill the background with the colour for places that no map has */
    void draw_no_map(Layout *layout);
    /** @brief Fill an area with the colour of land
     *  @param area An outline and its holes in `projection_mg` */
    void draw_land(const Transform &trans, Layout *layout, std::span<const PointList> area);
    void set_z_order(int z_order);
    /**
     * @brief Draw items with the element of a layout that is set in the display context
     */
    void displayitems_draw(std::span<displayitem> items, Layout *layout, display_context *dc);
    void font_destroy_all();
    int get_dpi_factor();

   signals:
    /* These are emitted from the core thread */
    void resized(int w, int h); /**< The map has a new size, it has to be drawn again */
    void predraw();             /**< The map is about to be drawn */

   private:
    std::optional<Graphics *> m_parent;
    NavitInterface &m_navit;
    NavitGraphicsFactory &m_factory;

    std::unique_ptr<NavitGraphicsInterface> m_graphicsInterface;
    GraphicsContext m_gcBackground;
    GraphicsContext m_gcMiddground;
    GraphicsContext m_gcForeground;

    QString m_default_font;
    std::array<std::unique_ptr<graphics_font>, 65> m_fonts; /**< Indexed by text size */

    point_rect m_r{};
    int m_font_size;
    int m_disabled = 0;
    /*
     * Counter for z_order of displayitems;
     */
    int m_current_z_order = 0;
    /** Images by path and size, contains `nullptr` for images that can't be loaded */
    using ImageCache = std::unordered_map<QString, std::unique_ptr<graphics_image>>;
    std::shared_ptr<ImageCache> m_image_cache;
    /* for dpi compensation */
    int m_dpi_factor;

    int dpi_unscale(int p);
    struct point dpi_unscale_point(struct point *p);
    void image_new_helper(
        graphics_image *image, const QString &path, const QString &name, int width, int height, int rotate);
    graphics_font *get_font(int size);
    void draw_polygon_with_holes_clipped(
        GraphicsContext *gc, std::span<const Point2i> pin, const DisplayitemPolyHoles &holes);
    std::span<const Point2i> dpi_scale_points(std::span<const Point2i> points, PointList &buffer);
    void multiline_label_draw(
        GraphicsContext *fg, GraphicsContext *bg, graphics_font *font, struct point pref, QString &label,
        int line_spacing);
    void displayitem_transform_holes(
        const Transform &trans, enum projection pro, const DisplayitemPolyHoles &in, DisplayitemPolyHoles &out,
        int mindist);
    void displayitem_draw_polygon(display_context *dc, std::span<const Point2i> pa, const DisplayitemPolyHoles &holes);
    void draw_polygon_with_holes(GraphicsContext *gc, std::span<const Point2i> pin, const DisplayitemPolyHoles &holes);
    void displayitem_draw_polyline(
        display_context *dc, LayoutPolyline *element, std::span<const Point2i> pa, std::span<int> widths);
    void displayitem_draw_circle(displayitem *di, display_context *dc, LayoutCircle *element, Point2i center);
    void displayitem_draw_text(
        displayitem *di, display_context *dc, LayoutText *element, std::span<const Point2i> coords);
    void displayitem_draw_icon(displayitem *di, display_context *dc, LayoutIcon *element, Point2i pos, Layout *layout);
    void display_draw_arrows(
        display_context *dc, std::span<const Point2i> pnt, std::span<const int> widths, int filled);
    void display_draw_spike(Point2i p, navit_float dx, navit_float dy, navit_float width, display_context *dc);
    void display_draw_spikes(
        display_context *dc, std::span<const Point2i> pnt, std::span<const int> widths, int distance);
    void displayitem_draw_pin(displayitem *di, display_context *dc, LayoutIcon *element, Point2i pos, Layout *layout);
    void displayitem_draw_image(displayitem *di, display_context *dc, Point2i pos);
};
