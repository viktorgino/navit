#pragma once

#include <functional>
#include <memory>
#include <span>
#include <vector>

#include <QImage>
#include <QObject>

#include "NavitInterface.h"

#include "coord.h"
#include "core/item_type.h"
#include "point.h"
#include "point2i.h"
#include "includes/common.h"

/** A font that was loaded by the graphics plugin */
class NavitGraphicsFontInterface {
   public:
    virtual ~NavitGraphicsFontInterface() = default;
};

/** An image that was loaded by the graphics plugin */
class NavitGraphicsImageInterface {
   public:
    virtual ~NavitGraphicsImageInterface() = default;
};

/** Colours and styles to draw with */
class NavitGraphicsContextInterface {
   public:
    virtual ~NavitGraphicsContextInterface() = default;
    virtual void set_foreground(const QColor &c) = 0;
    virtual void set_background(const QColor &c) = 0;
    virtual void set_texture(const NavitGraphicsImageInterface *img) = 0;
    virtual void set_linewidth(int width) = 0;
    virtual void set_dashes(int width, int offset, unsigned char dash_list[], int n) = 0;
};

/**
 * @brief Something to draw on
 *
 * All drawing, and everything that changes what is drawn, has to happen on the core thread, see core/core_thread.h
 */
class NavitGraphicsInterface {
   public:
    NavitGraphicsInterface() = default;
    virtual ~NavitGraphicsInterface() = default;
    virtual void draw_mode(DrawMode mode) = 0;
    virtual void draw_lines(NavitGraphicsContextInterface *gc, std::span<const Point2i> points) = 0;
    virtual void draw_polygon(NavitGraphicsContextInterface *gc, std::span<const Point2i> points) = 0;
    virtual void draw_rectangle(NavitGraphicsContextInterface *gc, struct point *p, int w, int h) = 0;
    virtual void draw_circle(NavitGraphicsContextInterface *gc, struct point *p, int r) = 0;
    virtual void draw_text(
        NavitGraphicsContextInterface *fg, NavitGraphicsContextInterface *bg, const NavitGraphicsFontInterface *font,
        QString &text, struct point *p, int dx, int dy) = 0;
    virtual void draw_image(
        NavitGraphicsContextInterface *fg, struct point *p, const NavitGraphicsImageInterface *img) = 0;
    virtual void draw_image_warp(
        NavitGraphicsContextInterface *fg, struct point *p, int count, const NavitGraphicsImageInterface *img) = 0;
    virtual void draw_polygon_with_holes(
        NavitGraphicsContextInterface *gc, std::span<const Point2i> outline, std::span<const PointList> holes) = 0;
    virtual void draw_drag(struct point *p) = 0;
    virtual std::unique_ptr<NavitGraphicsFontInterface> font_new(const QString &family, int size, int flags) = 0;
    virtual void background_gc(NavitGraphicsContextInterface *gc) = 0;
    virtual void overlay_disable(int disable) = 0;
    virtual void overlay_resize(struct point *p, int w, int h, int wraparound) = 0;
    /**
     * @brief Load an image
     *
     * @param path File to load
     * @param[in,out] w Width to scale the image to, or a value <= 0 to use the size of the image. Receives the size.
     * @param[in,out] h Same for the height
     * @param[out] hot Receives the center of the image, may be `nullptr`
     * @return The image, `nullptr` if it can't be loaded
     */
    virtual std::unique_ptr<NavitGraphicsImageInterface> image_new(
        const QString &path, int *w, int *h, struct point *hot, int rotation) = 0;
    /** @brief Use an image that was drawn by the program. It isn't scaled any more. */
    virtual std::unique_ptr<NavitGraphicsImageInterface> image_from(const QImage &image) = 0;
    virtual void get_text_bbox(
        const NavitGraphicsFontInterface *font, QString &text, int dx, int dy, struct point *ret, int estimate) = 0;
    virtual int show_native_keyboard(struct graphics_keyboard *kbd) = 0;
    virtual void hide_native_keyboard(struct graphics_keyboard *kbd) = 0;
    virtual navit_float get_dpi() = 0;
};

/** Implemented by the plugins that draw the map, see PluginRegistry */
class NavitGraphicsFactory {
   public:
    virtual ~NavitGraphicsFactory() = default;
    /** @param resized Has to be called on the core thread when the size of the map has changed */
    virtual std::unique_ptr<NavitGraphicsInterface> new_graphics(
        NavitInterface &navit, std::function<void(int w, int h)> resized) = 0;
    virtual std::unique_ptr<NavitGraphicsInterface> new_graphics_overlay(
        point position, int w, int h, int wraparound, NavitGraphicsInterface &parent) = 0;
    virtual std::unique_ptr<NavitGraphicsContextInterface> new_graphics_context() = 0;
};
#define NavitGraphicsFactory_iid "navit.NavitGraphicsFactory/3"
Q_DECLARE_INTERFACE(NavitGraphicsFactory, NavitGraphicsFactory_iid)
