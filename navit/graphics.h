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

#ifndef NAVIT_GRAPHICS_H
#define NAVIT_GRAPHICS_H
#include <array>
#include <memory>
#include <optional>
#include <unordered_map>
#include <cassert>
#include <span>
#include <vector>

#include <QObject>
#include <QDebug>

#include "NavitInterfaces.h"
#include "config_loader_layout.h"
#include "point2i.h"
#include "navit_wrapper.h"
#include "transform_2.h"
#include "graphics_polygons.h"

// #include <geos.h>

#include <glib.h>

extern "C" {
#include "coord.h"
#include "item.h"
#include "point.h"
}

typedef std::vector<PointList> DisplayitemPolyHoles;

struct attr;
struct point;
struct container;
struct graphics_font;
struct graphics_image;
struct transformation;
struct display_list;
struct mapset;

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
    char *lang;                              /**< The preferred language for text input, may be {@code NULL}. */
    struct graphics_keyboard_priv *gra_priv; /**< Private data determined by the graphics plugin. The
                                              *   graphics plugin is responsible for its management. If it
                                              *   uses this member, it must free the associated data in
                                              *   its {@code hide_native_keyboard} method. */
};

/** Magic value for unset/unspecified width/height. */
#define IMAGE_W_H_UNSET (-1)

/** @brief The functions to be implemented by graphics plugins.
 *
 * This struct lists the functions that Navit graphics plugins must implement.
 * The plugin must supply its list of function implementations from its plugin_init() function.
 * @see graphics_gtk_drawing_area#plugin_init()
 * @see graphics_android#plugin_init()
 */

/**
 * Describes areas at each edge of the application window which may be obstructed by the system UI.
 *
 * This allows the map to use all available space, including areas which may be obscured by system UI
 * elements, while constraining other elements such as OSDs or UI controls to an area that is guaranteed
 * to be visible as long as Navit is in the foreground.
 */
struct padding {
    int left;
    int top;
    int right;
    int bottom;
};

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
    struct item item{};
    QString label;
    QString icon_src;           /**< Icon of a custom POI */
    DisplayitemPolyHoles holes; /**< Polygons to cut out of the area described by `coords` */
    int z_order = 0;
    int flags = 0;
    PointList coords;
};

/* prototypes */
enum attr_type;
enum item_type;
struct attr;
struct attr_iter;
struct callback;
struct displaylist;
struct displaylist_handle;
struct graphics_font;
struct graphics_image;
struct item;
struct itemgra;
struct layout;
struct mapset;
struct point;
struct point_rect;
struct transformation;

class Graphics;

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
    void set_texture(const struct graphics_image *img);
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
    const struct graphics_image *img = nullptr; /**< Owned by the image cache of the graphics */
    enum projection pro {};
    int mindist = 0;
    struct transformation *trans = nullptr;
    enum item_type type {};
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
    Graphics(NavitInterface &navit, GraphicsFunctions &graphicsFunctions, QObject *parent = nullptr);
    Graphics(
        NavitInterface &navit, Graphics &parent_graphics, point *p, int w, int h, int wraparound,
        QObject *parent = nullptr);
    ~Graphics() override;
    GraphicsFunctions &get_graphics_functions();
    NavitGraphicsInterface &get_graphics_interface();
    NavitInterface &get_navit_interface();

    int set_attr(struct attr *attr);
    void set_rect(struct point_rect *pr);
    int get_attr(enum attr_type type, struct attr *attr, struct attr_iter *iter);
    void overlay_resize(struct point *p, int w, int h, int wraparound);
    void gc_init();
    void init();

    /**
     * @brief Run a task on the thread that has to be used for drawing, see NavitGraphicsInterface::run_on_render_thread
     */
    void run_on_render_thread(std::function<void()> task, bool wait = false);
    void post_to_render_thread(std::function<void()> task);
    void stop_render_thread();
    void *get_data(const char *type);
    void add_callback(struct callback *cb);
    void remove_callback(struct callback *cb);
    std::unique_ptr<graphics_font> font_new(int size, int flags);
    std::unique_ptr<graphics_font> named_font_new(const QString &font, int size, int flags);
    /* Images are owned by a cache that is shared with the overlays */
    const struct graphics_image *image_new_scaled(QString &path, int w, int h);
    const struct graphics_image *image_new_scaled_rotated(QString &path, int w, int h, int rotate);
    const struct graphics_image *image_new(QString &path);
    void draw_mode(enum draw_mode_num mode, bool call_callback = false);
    void draw_lines(GraphicsContext *gc, std::span<const Point2i> p);
    void draw_circle(GraphicsContext *gc, Point2i p, int r);
    void draw_rectangle(GraphicsContext *gc, Point2i p, int w, int h);
    void draw_rectangle_rounded(GraphicsContext *gc, struct point *plu, int w, int h, int r, int fill);
    void draw_text(
        GraphicsContext *gc1, GraphicsContext *gc2, struct graphics_font *font, QString &text, Point2i p, int dx,
        int dy);
    void draw_polygon(GraphicsContext *gc, std::span<const Point2i> pin);
    void get_text_bbox(struct graphics_font *font, QString &text, int dx, int dy, struct point *ret, int estimate);
    void overlay_disable(int disable);
    int is_disabled();
    void draw_image(GraphicsContext *gc, struct point *p, const struct graphics_image *img);
    void draw_image_warp(GraphicsContext *gc, Point2i p, const struct graphics_image *img);
    int draw_drag(struct point *p);
    void background_gc(GraphicsContext *gc);
    void draw_text_std(int text_size, QString &text, Point2i p);
    static QString icon_path(QString icon);
    QString texture_path(QString &texture);
    void draw_itemgra(LayoutItemGraph *itemGraph, struct transformation *t, char *label);

    void display_draw_arrow(
        Point2i p, navit_float dx, navit_float dy, navit_float width, struct display_context *dc, int filled);

    struct item *displayitem_get_item(struct displayitem *di);
    int displayitem_get_coord_count(struct displayitem *di);
    QString displayitem_get_label(struct displayitem *di);
    int displayitem_get_displayed(struct displayitem *di);
    int displayitem_get_z_order(struct displayitem *di);

    int show_native_keyboard(struct graphics_keyboard *kbd);
    int hide_native_keyboard(struct graphics_keyboard *kbd);
    void draw_polygon_clipped(GraphicsContext *gc, std::span<const Point2i> pin);
    void draw_polyline_clipped(GraphicsContext *gc, std::span<const Point2i> pa, std::span<const int> widths, int poly);
    navit_float get_dpi();
    void dpi_patch(struct callback_list *l, enum attr_type type, int pcount, void **p);
    int dpi_scale(int p);
    Point2i dpi_scale_point(Point2i p);
    struct point dpi_scale_point(const struct point *p);
    void label_line(
        GraphicsContext *fg, GraphicsContext *bg, struct graphics_font *font, std::span<const Point2i> points,
        QString &label);
    static void static_dpi_patch(struct callback_list *l, enum attr_type type, int pcount, void **p, void *context);

    void set_layout(Layout *layout);
    void draw_background();
    void set_z_order(int z_order);
    /**
     * @brief Draw items with the element of a layout that is set in the display context
     */
    void displayitems_draw(std::span<struct displayitem> items, Layout *layout, struct display_context *dc);
    void font_destroy_all();
    int get_dpi_factor();

   private:
    std::optional<Graphics *> m_parent;
    NavitInterface &m_navit;
    GraphicsFunctions &m_graphics_functions;

    callback_list *m_callbacks;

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
    int set_attr_do(struct attr *attr);
    void image_new_helper(
        graphics_image *image, const QString &path, const QString &name, int width, int height, int rotate);
    struct graphics_font *get_font(int size);
    void draw_polygon_with_holes_clipped(
        GraphicsContext *gc, std::span<const Point2i> pin, const DisplayitemPolyHoles &holes);
    std::span<const Point2i> dpi_scale_points(std::span<const Point2i> points, PointList &buffer);
    void multiline_label_draw(
        GraphicsContext *fg, GraphicsContext *bg, struct graphics_font *font, struct point pref, QString &label,
        int line_spacing);
    void displayitem_transform_holes(
        struct transformation *trans, enum projection pro, const DisplayitemPolyHoles &in, DisplayitemPolyHoles &out,
        int mindist);
    void displayitem_draw_polygon(
        struct display_context *dc, std::span<const Point2i> pa, const DisplayitemPolyHoles &holes);
    void draw_polygon_with_holes(GraphicsContext *gc, std::span<const Point2i> pin, const DisplayitemPolyHoles &holes);
    void displayitem_draw_polyline(
        struct display_context *dc, LayoutPolyline *element, std::span<const Point2i> pa, std::span<int> widths);
    void displayitem_draw_circle(
        struct displayitem *di, struct display_context *dc, LayoutCircle *element, Point2i center);
    void displayitem_draw_text(
        struct displayitem *di, struct display_context *dc, LayoutText *element, std::span<const Point2i> coords,
        const DisplayitemPolyHoles &holes);
    void displayitem_draw_icon(
        struct displayitem *di, struct display_context *dc, LayoutIcon *element, Point2i pos, Layout *layout);
    void display_draw_arrows(
        struct display_context *dc, std::span<const Point2i> pnt, std::span<const int> widths, int filled);
    void display_draw_spike(Point2i p, navit_float dx, navit_float dy, navit_float width, struct display_context *dc);
    void display_draw_spikes(
        struct display_context *dc, std::span<const Point2i> pnt, std::span<const int> widths, int distance);
    void displayitem_draw_image(struct displayitem *di, struct display_context *dc, Point2i pos);
};

#endif
