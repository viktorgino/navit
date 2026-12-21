#pragma once

#include <functional>
#include <memory>
#include <span>
#include <vector>

#include <QObject>

#include "NavitInterface.h"

#include "coord.h"
#include "item.h"
#include "point.h"
#include "point2i.h"
#include "attr.h"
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

class NavitGraphicsInterface {
   public:
    NavitGraphicsInterface() = default;
    virtual ~NavitGraphicsInterface() = default;
    virtual void draw_mode(enum draw_mode_num mode) = 0;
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
    virtual void *get_data(const char *type) = 0;
    virtual void get_text_bbox(
        const NavitGraphicsFontInterface *font, QString &text, int dx, int dy, struct point *ret, int estimate) = 0;
    virtual int set_attr(struct attr *attr) = 0;
    virtual int show_native_keyboard(struct graphics_keyboard *kbd) = 0;
    virtual void hide_native_keyboard(struct graphics_keyboard *kbd) = 0;
    virtual navit_float get_dpi() = 0;
    virtual void resize_callback(int w, int h) = 0;

    /* All drawing, and everything that changes what is drawn, has to happen on the render thread of the graphics. */

    /**
     * @brief Run a task on the render thread
     *
     * The task is run right away if this is called from the render thread, or if the render thread was stopped.
     *
     * @param task The task to run
     * @param wait Return only after the task has finished. Must not be used while holding a lock the render thread
     * needs.
     */
    virtual void run_on_render_thread(std::function<void()> task, bool wait) = 0;
    /**
     * @brief Run a task on the render thread, after everything that is already queued there
     *
     * Never runs the task from within the call. The task is dropped if the render thread was stopped.
     */
    virtual void post_to_render_thread(std::function<void()> task) = 0;
    /**
     * @brief Finish what the render thread is doing and stop it. Can be called more than once.
     */
    virtual void stop_render_thread() = 0;
};

/** Functions provided by a graphics plugin */
struct GraphicsFunctions {
    std::unique_ptr<NavitGraphicsInterface> (*new_graphics)(NavitInterface &, callback_list *);
    std::unique_ptr<NavitGraphicsInterface> (*new_graphics_overlay)(
        point, int, int, int, NavitGraphicsInterface &parent);
    std::unique_ptr<NavitGraphicsContextInterface> (*new_graphics_context)();
};
