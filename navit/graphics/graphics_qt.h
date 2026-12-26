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
#include <QFont>
#include <QImage>
#include <QList>
#include <QMutex>
#include <QPen>
#include <QObject>
#include <memory>
#include <optional>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QDebug>
#include "core/map_transform.h"
#include "navitcontroller.h"
#include "NavitInterfaces.h"

class GraphicsImageQt : public NavitGraphicsImageInterface {
   public:
    explicit GraphicsImageQt(const QImage &image) : m_image(image) {}
    const QImage &image() const { return m_image; }

   private:
    QImage m_image;
};

class GraphicsFontQt : public NavitGraphicsFontInterface {
   public:
    explicit GraphicsFontQt(const QFont &font) : m_font(font) {}
    const QFont &font() const { return m_font; }

   private:
    QFont m_font;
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
    QColor background;             /**< Colour of the area which isn't covered by the map, invalid if there is none */
    QList<Overlay> overlays;       /**< Enabled overlays, bottom most first */
    std::optional<Transform> view; /**< Where the places of the map are in the picture, nothing before the first one */
};

class GraphicsQt;

class GraphicsContextQt : public NavitGraphicsContextInterface {
   public:
    void set_linewidth(int width) override;
    void set_dashes(int width, int offset, unsigned char dash_list[], int n) override;
    void set_foreground(const QColor &c) override;
    void set_background(const QColor &c) override;
    void set_texture(const NavitGraphicsImageInterface *img) override;

    const QPen &pen() const { return m_pen; }
    const QBrush &brush() const { return m_brush; }

   private:
    QPen m_pen;
    QBrush m_brush{Qt::SolidPattern};
};

class GraphicsQt : public QObject, public NavitGraphicsInterface {
    Q_OBJECT
   public:
    /** @param resized Is called on the core thread when the size of the map has changed */
    GraphicsQt(NavitInterface &navit, std::function<void(int w, int h)> resized, QObject *parent = nullptr);
    GraphicsQt(point p, int w, int h, int wraparound, NavitGraphicsInterface &parent);
    ~GraphicsQt();

    void draw_mode(DrawMode mode) override;
    void draw_lines(NavitGraphicsContextInterface *gc, std::span<const Point2i> points) override;
    void draw_polygon(NavitGraphicsContextInterface *gc, std::span<const Point2i> points) override;
    void draw_rectangle(NavitGraphicsContextInterface *gc, struct point *p, int w, int h) override;
    void draw_circle(NavitGraphicsContextInterface *gc, struct point *p, int r) override;
    void draw_text(
        NavitGraphicsContextInterface *fg, NavitGraphicsContextInterface *bg, const NavitGraphicsFontInterface *font,
        QString &text, struct point *p, int dx, int dy) override;
    void draw_image(
        NavitGraphicsContextInterface *fg, struct point *p, const NavitGraphicsImageInterface *img) override;
    void draw_image_warp(
        NavitGraphicsContextInterface *fg, struct point *p, int count, const NavitGraphicsImageInterface *img) override;
    void draw_polygon_with_holes(
        NavitGraphicsContextInterface *gc, std::span<const Point2i> outline, std::span<const PointList> holes) override;
    void draw_drag(struct point *p) override;
    void background_gc(NavitGraphicsContextInterface *gc) override;
    std::unique_ptr<NavitGraphicsImageInterface> image_new(
        const QString &path, int *w, int *h, struct point *hot, int rotation) override;
    std::unique_ptr<NavitGraphicsImageInterface> image_from(const QImage &image) override;
    void get_text_bbox(
        const NavitGraphicsFontInterface *font, QString &text, int dx, int dy, struct point *ret,
        int estimate) override;
    int show_native_keyboard(struct graphics_keyboard *kbd) override;
    void hide_native_keyboard(struct graphics_keyboard *kbd) override;
    navit_float get_dpi() override;

    std::unique_ptr<NavitGraphicsFontInterface> font_new(const QString &family, int size, int flags) override;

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
    std::function<void(int, int)> m_resized;  /**< Only set for the root graphics */
    std::unique_ptr<NavitController> m_navit; /**< Only set for the root graphics */

    /* Drawing state, only to be used by the core thread */
    QElapsedTimer m_elapsedTimer;
    QSize m_size;
    QPoint m_position;
    QImage m_back;
    std::unique_ptr<QPainter> m_painter;
    int m_use_count = 0;
    /** Not owned. Who has set it has to keep it until it sets another one, or this isn't used for drawing any more. */
    GraphicsContextQt *m_background_gc = nullptr;

    /* What is on the screen, protected by m_frame_mutex of the root graphics */
    mutable QMutex m_frame_mutex;
    QImage m_front;
    QPoint m_front_position;
    QColor m_front_background;
    std::optional<Transform> m_front_view; /**< Only set for the root graphics */
    bool m_disable = false;
    QList<GraphicsQt *> m_overlays; /**< Not owned, an overlay removes itself when it is destroyed */

    void overlay_add(GraphicsQt &overlay);
    void overlay_remove(GraphicsQt &overlay);
    void begin_draw(bool keep_content);
    void end_draw();
    void collect_overlays(QList<GraphicsFrame::Overlay> &overlays) const;
};

class GraphicsQtPlugin : public QObject, public NavitGraphicsFactory {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID NavitGraphicsFactory_iid FILE "graphics_qt.json")
    Q_INTERFACES(NavitGraphicsFactory)

   public:
    /** Makes the types for QML available */
    GraphicsQtPlugin();

    std::unique_ptr<NavitGraphicsInterface> new_graphics(
        NavitInterface &navit, std::function<void(int w, int h)> resized) override;
    std::unique_ptr<NavitGraphicsInterface> new_graphics_overlay(
        point position, int w, int h, int wraparound, NavitGraphicsInterface &parent) override;
    std::unique_ptr<NavitGraphicsContextInterface> new_graphics_context() override;
};

#endif
