/**
 * Navit, a modular navigation system.
 * Copyright (C) 2005-2017 Navit Team
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * version 2 as published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA  02110-1301, USA.
 */

#ifndef __graphics_qt_h
#define __graphics_qt_h

#include <QBrush>
#include <QGuiApplication>
#include <QPainter>
#include <QElapsedTimer>
#include <QImage>
#include <QList>
#include <QMutex>
#include <QPen>
#include <glib.h>
#include <QObject>
#include <memory>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QDebug>
#include "navitinstance.h"
#include "NavitInterfaces.h"

#ifndef HAVE_FREETYPE
#define HAVE_FREETYPE 0
#endif

#if HAVE_FREETYPE
#include "navit/font/freetype/font_freetype.h"
#endif

struct graphics_gc_priv;
struct graphics_priv;

struct graphics_image_priv {
    QImage image;
};

/**
 * @brief A finished picture of the map and its overlays
 *
 * The images are shallow copies of the front buffers. They are never drawn to again, so a frame can be used from any
 * thread for as long as it is needed.
 */
struct GraphicsFrame {
    struct Overlay {
        QImage image;
        QPoint position;
    };
    QImage map;
    QColor background;       /**< Colour of the area which isn't covered by the map, invalid if there is none */
    QList<Overlay> overlays; /**< Enabled overlays, bottom most first */
};

class GraphicsQt;

class GraphicsContextQt : public QObject, public NavitGraphicsContextInterface {
    Q_OBJECT
   public:
    GraphicsContextQt();
    ~GraphicsContextQt();
    void set_linewidth(int width) override;
    void set_dashes(int width, int offset, unsigned char dash_list[], int n) override;
    void set_foreground(const QColor &c) override;
    void set_background(const QColor &c) override;
    void set_texture(struct graphics_image *img) override;

    QPen &pen();
    QBrush &brush();

    QPen &bg_pen();
    QBrush &bg_brush();

   private:
    GraphicsQt *m_graphics;
    QPen m_pen;
    QBrush m_brush;
    QPen m_bg_pen;
    QBrush m_bg_brush;
};

class GraphicsQt : public QObject, public NavitGraphicsInterface {
    Q_OBJECT
   public:
#if HAVE_FREETYPE
    GraphicsQt(Navit &nav, graphics_methods *meth, callback_list *cbl);
#error "GraphicsQt doesn't implement freetype"
#else
    GraphicsQt(NavitInterface &navit, callback_list *cbl, QObject *parent = nullptr);
    GraphicsQt(point p, int w, int h, int wraparound, NavitGraphicsInterface &parent);
#endif
    ~GraphicsQt();

    void draw_mode(enum draw_mode_num mode) override;
    void draw_lines(NavitGraphicsContextInterface *gc, std::span<const Point2i> points) override;
    void draw_polygon(NavitGraphicsContextInterface *gc, std::span<const Point2i> points) override;
    void draw_rectangle(NavitGraphicsContextInterface *gc, struct point *p, int w, int h) override;
    void draw_circle(NavitGraphicsContextInterface *gc, struct point *p, int r) override;
    void draw_text(
        NavitGraphicsContextInterface *fg, NavitGraphicsContextInterface *bg, struct graphics_font_priv *font,
        QString &text, struct point *p, int dx, int dy) override;
    void draw_image(NavitGraphicsContextInterface *fg, struct point *p, struct graphics_image_priv *img) override;
    void draw_image_warp(
        NavitGraphicsContextInterface *fg, struct point *p, int count, struct graphics_image_priv *img) override;
    void draw_polygon_with_holes(
        NavitGraphicsContextInterface *gc, std::span<const Point2i> outline, std::span<const PointList> holes) override;
    void draw_drag(struct point *p) override;
    void background_gc(NavitGraphicsContextInterface *gc) override;
    struct graphics_image_priv *image_new(
        struct graphics_image_methods *meth, QString &path, int *w, int *h, struct point *hot, int rotation) override;
    void image_free(struct graphics_image_priv *priv) override;
    void *get_data(const char *type) override;
    void get_text_bbox(
        struct graphics_font_priv *font, QString &text, int dx, int dy, struct point *ret, int estimate) override;
    int set_attr(struct attr *attr) override;
    int show_native_keyboard(struct graphics_keyboard *kbd) override;
    void hide_native_keyboard(struct graphics_keyboard *kbd) override;
    navit_float get_dpi() override;

    graphics_font_priv *font_new(char *font, int size, int flags) override;
    void font_destroy(struct graphics_font_priv *font) override;

    void resize_callback(int w, int h) override;
    void run_on_render_thread(std::function<void()> task, bool wait) override;
    void post_to_render_thread(std::function<void()> task) override;
    void stop_render_thread() override;
    int fullscreen(int on);
    static int static_fullscreen(struct window *w, int on);
    callback_list *get_callbacks();

    void overlay_disable(int disable) override;
    void overlay_resize(struct point *p, int w, int h, int wraparound) override;
    void resize(int w, int h);

    /**
     * @brief Get the most recently finished picture. Can be called from any thread.
     */
    GraphicsFrame frame() const;

   private:
    GraphicsQt *const m_parent; /**< The graphics this is an overlay of, `nullptr` for the root graphics */
    GraphicsQt &m_root;
    callback_list *m_callbacks = nullptr;
    std::unique_ptr<NavitInstance> m_navitInstance; /**< Only set for the root graphics */

    /* Drawing state, only to be used by the thread that draws (see run_on_render_thread) */
    QElapsedTimer m_elapsedTimer;
    QSize m_size;
    QPoint m_position;
    QImage m_back;
    std::unique_ptr<QPainter> m_painter;
    int m_use_count = 0;
    GraphicsContextQt *m_background_gc = nullptr;

    /* What is on the screen, protected by m_frame_mutex of the root graphics */
    mutable QMutex m_frame_mutex;
    QImage m_front;
    QPoint m_front_position;
    QColor m_front_background;
    bool m_disable = false;
    QList<GraphicsQt *> m_overlays;
#if HAVE_FREETYPE
    struct font_priv *(*font_freetype_new)(void *meth);
    struct font_freetype_methods freetype_methods;
#endif

    void overlay_add(GraphicsQt &overlay);
    void overlay_remove(GraphicsQt &overlay);
    void begin_draw(bool keep_content);
    void end_draw();
    void collect_overlays(QList<GraphicsFrame::Overlay> &overlays) const;
};

#endif
