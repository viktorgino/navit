/**
 * Navit, a modular navigation system.
 * Copyright (C) 2005-2008 Navit Team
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

// ##############################################################################################################
// #
// # File: graphics.c
// # Description:
// # Comment:
// # Authors: Martin Schaller (04/2008)
// #
// ##############################################################################################################

#include <algorithm>
#include <ranges>
#include <stdlib.h>
#include <stdio.h>
#include <math.h>

#include <QFlags>
#include <QRegularExpression>

#include "graphics.h"
#include "core/logging.h"

#include "config.h"
#include "string.h"
#include "point.h"
#include "projection.h"
#include "core/item_type.h"
#include "coord.h"
#include "place_pins.h"
#include "runtime_paths.h"

constexpr QColor COLOR_WHITE_ = QColor(0xff, 0xff, 0xff, 0xff);
constexpr QColor COLOR_BLACK_ = QColor(0x00, 0x00, 0x00, 0xff);
constexpr QColor COLOR_BACKGROUND_ = QColor(0xFF, 0xEF, 0xB7, 0xFF);
constexpr QColor COLOR_TRANSPARENT = QColor(0x00, 0x00, 0x00, 0xff);

constexpr uint8_t UNDERGROUND_ALPHA_ = 0xFF;

// ##############################################################################################################
// # Description:
// # Comment:
// # Authors: Martin Schaller (04/2008)
// ##############################################################################################################
/**
 * @brief graphics object
 * A graphics object serves as the target for drawing operations.
 * It encapsulates various settings, and a drawing target, such as an image buffer or a window.
 * Currently, in Navit, there is always one main graphics object, which is used to draw the
 * map, and optionally additional graphics objects for overlays.
 * @see overlay_new()
 * @see GraphicsContext
 */

int Graphics::dpi_scale(int p) {
    int result;
    result = p * m_dpi_factor;
    return result;
}
Point2i Graphics::dpi_scale_point(Point2i p) { return {dpi_scale(p.x), dpi_scale(p.y)}; }
struct point Graphics::dpi_scale_point(const struct point *p) { return {dpi_scale(p->x), dpi_scale(p->y)}; }

/**
 * @brief Scale a list of points for the graphics backend
 *
 * @param points Points to scale
 * @param buffer Storage for the scaled points, untouched if there is nothing to scale
 * @returns The scaled points. Either refers to `buffer` or to `points`.
 */
std::span<const Point2i> Graphics::dpi_scale_points(std::span<const Point2i> points, PointList &buffer) {
    if (m_dpi_factor == 1) return points;
    buffer.clear();
    buffer.reserve(points.size());
    for (Point2i p : points) buffer.push_back(dpi_scale_point(p));
    return buffer;
}
int Graphics::dpi_unscale(int p) {
    int result;
    result = p / m_dpi_factor;
    return result;
}
struct point Graphics::dpi_unscale_point(struct point *p) {
    struct point result = {-1, -1};
    result.x = dpi_unscale(p->x);
    result.y = dpi_unscale(p->y);
    return result;
}

void Graphics::set_rect(struct point_rect *pr) { m_r = *pr; }

Graphics::Graphics(NavitInterface &navit, NavitGraphicsFactory &factory, QObject *parent)
    : QObject(parent),
      m_parent(std::nullopt),
      m_navit(navit),
      m_factory(factory),
      m_graphicsInterface(
          m_factory.new_graphics(navit, [this](int w, int h) { emit resized(dpi_unscale(w), dpi_unscale(h)); })),
      m_gcBackground(*this),
      m_gcMiddground(*this),
      m_gcForeground(*this),
      m_image_cache(std::make_shared<ImageCache>()) {
    /* start with no scaling */
    m_dpi_factor = 1;
    // TODO: Add configurable DPI scaling

    m_font_size = 20;
}

/**
 * @brief Create a new graphics overlay.
 * An overlay is a graphics object that is independent of the main graphics object. When
 * drawing everything to a window, the overlay will be shown on top of the main graphics
 * object. Navit uses overlays for OSD elements and for the vehicle on the map.
 * This allows updating OSD elements and the vehicle without redrawing the map.
 *
 * @param parent parent graphics context (should be the main graphics context as returned by
 *        new)
 * @param p drawing position for the overlay
 * @param w width of overlay
 * @param h height of overlay
 * @param wraparound use wraparound (0/1). If set, position, width and height "wrap around":
 * negative position coordinates wrap around the window, negative width/height specify
 * difference to window width/height.
 * @returns new overlay
 * @author Martin Schaller (04/2008)
 */

Graphics::Graphics(
    NavitInterface &navit, Graphics &parent_graphics, point *p, int w, int h, int wraparound, QObject *parent)
    : QObject(parent),
      m_parent(&parent_graphics),
      m_navit(navit),
      m_factory(parent_graphics.get_factory()),
      m_graphicsInterface(m_factory.new_graphics_overlay(
          parent_graphics.dpi_scale_point(p), parent_graphics.dpi_scale(w), parent_graphics.dpi_scale(h), wraparound,
          parent_graphics.get_graphics_interface())),
      m_gcBackground(*this),
      m_gcMiddground(*this),
      m_gcForeground(*this),
      m_image_cache(parent_graphics.m_image_cache) {
    assert(m_parent);

    point_rect pr = {
        .lu =
            {
                .x = 0,
                .y = 0,
            },
        .rl =
            {
                .x = w,
                .y = h,

            },
    };

    m_dpi_factor = parent_graphics.get_dpi_factor();

    m_font_size = 20;
    set_rect(&pr);
}

Graphics::~Graphics() = default;

NavitGraphicsFactory &Graphics::get_factory() { return m_factory; }

NavitGraphicsInterface &Graphics::get_graphics_interface() { return *m_graphicsInterface; }

NavitInterface &Graphics::get_navit_interface() { return m_navit; }

/**
 * @brief Alters the size, position and wraparound for an overlay
 *
 * @param this_ The overlay's graphics struct
 * @param p The new position of the overlay
 * @param w The new width of the overlay
 * @param h The new height of the overlay
 * @param wraparound The new wraparound of the overlay
 */
void Graphics::overlay_resize(struct point *p, int w, int h, int wraparound) {
    struct point p_scaled;
    int w_scaled, h_scaled;

    p_scaled = dpi_scale_point(p);
    w_scaled = dpi_scale(w);
    h_scaled = dpi_scale(h);
    m_graphicsInterface->overlay_resize(&p_scaled, w_scaled, h_scaled, wraparound);
}

void Graphics::gc_init() {
    QColor background = {COLOR_BACKGROUND_};
    QColor black = {COLOR_BLACK_};
    QColor white = {COLOR_WHITE_};

    m_gcBackground.set_background(background);
    m_gcBackground.set_foreground(background);
    m_gcMiddground.set_background(black);
    m_gcMiddground.set_foreground(white);
    m_gcForeground.set_background(white);
    m_gcForeground.set_foreground(black);
}

/**
 * FIXME
 * @param <>
 * @returns <>
 * @author Martin Schaller (04/2008)
 */
void Graphics::init() {
    gc_init();
    background_gc(&m_gcBackground);
}

/**
 * FIXME
 * @param <>
 * @returns <>
 * @author Martin Schaller (04/2008)
 */
std::unique_ptr<graphics_font> Graphics::font_new(int size, int flags) {
    return named_font_new(m_default_font, size, flags);
}

std::unique_ptr<graphics_font> Graphics::named_font_new(const QString &font, int size, int flags) {
    auto ret = std::make_unique<graphics_font>();
    ret->priv = m_graphicsInterface->font_new(font, dpi_scale(size), flags);
    return ret;
}

/**
 * Free all loaded fonts.
 * Used when switching layouts.
 */
void Graphics::font_destroy_all() { m_fonts = {}; }

/**
 * @brief Create a new image from file path, optionally scaled to w and h pixels.
 *
 * @param gra the graphics instance
 * @param path path of the image to load
 * @param w width to rescale to, or IMAGE_W_H_UNSET for original width
 * @param h height to rescale to, or IMAGE_W_H_UNSET for original height
 * @returns <>
 * @author Martin Schaller (04/2008)
 */
const graphics_image *Graphics::image_new_scaled(QString &path, int w, int h) {
    return image_new_scaled_rotated(path, w, h, 0);
}

void Graphics::image_new_helper(
    graphics_image *image, const QString &path, const QString &name, int width, int height, int rotate) {
    int i = 0;
    int stdsizes[] = {8, 12, 16, 22, 24, 32, 36, 48, 64, 72, 96, 128, 192, 256};
    const int numstdsizes = sizeof(stdsizes) / sizeof(int);
    int sz;
    int mode = 1;
    int bmstd = 0;
    sz = width > 0 ? width : height;
    while (mode <= 8) {
        QString new_name;
        int n;
        switch (mode) {
            case 1:
                /* The best variant both for cpu usage and quality would be prescaled png of a needed size */
                mode++;
                if (width != IMAGE_W_H_UNSET && height != IMAGE_W_H_UNSET) {
                    new_name = QString("%1_%2_%3.png").arg(name).arg(width).arg(height);
                }
                break;
            case 2:
                mode++;
                /* Try to load image by the exact name given by user. For example, if she wants to
                  scale some prescaled png variant to a new size given as function params, or have
                  default png image to be displayed unscaled. */
                new_name = path;
                break;
            case 3:
                mode++;
                /* Next, try uncompressed and compressed svgs as they should give best quality but
                   rendering might take more cpu resources when the image is displayed for the first time */
                new_name = name + ".svg";
                break;
            case 4:
                mode++;
                new_name = name + ".svgz";
                break;
            case 5:
                mode++;
                i = 0;
                /* If we have no size specifiers, try the default png now */
                if (sz <= 0) {
                    new_name = name + ".png";
                    break;
                }
                /* Find best matching size from standard row */
                for (bmstd = 0; bmstd < numstdsizes; bmstd++)
                    if (stdsizes[bmstd] > sz) break;
                i = 1;
            /* Fall through */
            case 6:
                /* Select best matching image from standard row */
                if (sz > 0) {
                    /* If size were specified, start with bmstd and then try standard sizes in row
                     * bmstd, bmstd+1, bmstd+2, .. numstdsizes-1, bmstd-1, bmstd-2, .., 0 */
                    n = bmstd + i;
                    if ((bmstd + i) >= numstdsizes) n = numstdsizes - i - 1;

                    if (++i == numstdsizes) mode++;
                }
                else {
                    /* If no size were specified, start with the smallest standard size and then try following ones */
                    n = i++;
                    if (i == numstdsizes) mode += 2;
                }
                if (n < 0 || n >= numstdsizes) break;
                new_name = QString("%1_%2_%2.png").arg(name).arg(stdsizes[n]);
                break;

            case 7:
                /* Scaling the default prescaled png of unknown size to the needed size will give random quality loss */
                mode++;
                new_name = name + ".png";
                break;
            case 8:
                /* xpm format is used as a last resort, because its not widely supported and we are moving to svg and
                 * png formats */
                mode++;
                new_name = name + ".xpm";
                break;
        }
        if (new_name.isEmpty()) continue;

        image->width = width;
        image->height = height;

        if (image->width != IMAGE_W_H_UNSET) image->width = dpi_scale(image->width);
        if (image->height != IMAGE_W_H_UNSET) image->height = dpi_scale(image->height);
        image->priv = m_graphicsInterface->image_new(new_name, &image->width, &image->height, &image->hot, rotate);
        image->hot = dpi_unscale_point(&image->hot);
        if (image->width != IMAGE_W_H_UNSET) image->width = dpi_unscale(image->width);
        if (image->height != IMAGE_W_H_UNSET) image->height = dpi_unscale(image->height);

        if (image->priv) {
            break;
        }
    }
}

ImagePath ImagePath::parse(const QString &path) {
    ImagePath ret;
    ret.name = path;
    /* only up to four characters after the last dot are an extension, and only a name with an extension has a size */
    const qsizetype dot = path.lastIndexOf('.');
    if (dot < 0 || path.size() - dot > 5) return ret;
    ret.name = path.left(dot);

    static const QRegularExpression sized(
        QStringLiteral(R"(\A(.+)_([0-9]+)_([0-9]+)\z)"), QRegularExpression::DotMatchesEverythingOption);
    if (const QRegularExpressionMatch match = sized.match(ret.name); match.hasMatch()) {
        ret.name = match.captured(1);
        ret.width = match.captured(2).toInt();
        ret.height = match.captured(3).toInt();
    }
    return ret;
}

/**
 * @brief Create a new image from file path, optionally scaled to w and h pixels and rotated.
 *
 * @param gra the graphics instance
 * @param path path of the image to load
 * @param w width to rescale to, or IMAGE_W_H_UNSET for original width
 * @param h height to rescale to, or IMAGE_W_H_UNSET for original height
 * @param rotate angle to rotate the image, in 90 degree steps (not supported by all plugins).
 * @returns <>
 * @author Martin Schaller (04/2008)
 */
const graphics_image *Graphics::image_new_scaled_rotated(QString &path, int w, int h, int rotate) {
    const QString key = QString("%1*%2*%3*%4").arg(path).arg(w).arg(h).arg(rotate);
    if (const auto cached = m_image_cache->find(key); cached != m_image_cache->end()) return cached->second.get();

    auto image = std::make_unique<graphics_image>();
    image->height = h;
    image->width = w;

    for (const QString &file : NavitPaths::expand(path)) {
        ImagePath parts = ImagePath::parse(file);
        /* If exact h and w values were given as function parameters, they take precedence over values guessed from the
         * image name */
        if (w != IMAGE_W_H_UNSET) parts.width = w;
        if (h != IMAGE_W_H_UNSET) parts.height = h;

        image_new_helper(image.get(), file, parts.name, parts.width, parts.height, rotate);
        if (image->priv) break;
    }

    if (!image->priv) {
        qCWarning(lcGraphics, "No image for %s", path.toLocal8Bit().data());
        image.reset();
    }
    return (*m_image_cache->insert_or_assign(key, std::move(image)).first).second.get();
}

/**
 * Create a new image from file path
 * @param gra the graphics instance
 * @param path path of the image to load
 * @returns <>
 * @author Martin Schaller (04/2008)
 */
const graphics_image *Graphics::image_new(QString &path) {
    return image_new_scaled_rotated(path, IMAGE_W_H_UNSET, IMAGE_W_H_UNSET, 0);
}

/**
 * @brief Start or finish a set of drawing operations.
 *
 * draw_mode(DrawMode::Begin) must be invoked before performing any drawing
 * operations; this allows the graphics driver to perform any necessary setup.
 * draw_mode(DrawMode::End) must be invoked to finish a set of drawing operations;
 * this will typically clean up drawing resources and display the drawing result.
 * @param this_ graphics object that is being drawn to
 * @param mode specify beginning or end of drawing
 * @author Martin Schaller (04/2008)
 */
void Graphics::draw_mode(DrawMode mode, bool is_map) {
    if (is_map && mode != DrawMode::End) emit predraw();
    m_graphicsInterface->draw_mode(mode);
}

/**
 * FIXME
 * @param <>
 * @returns <>
 * @author Martin Schaller (04/2008)
 */
void Graphics::draw_lines(GraphicsContext *gc, std::span<const Point2i> p) {
    PointList buffer;
    m_graphicsInterface->draw_lines(&gc->get_context_interface(), dpi_scale_points(p, buffer));
}

/**
 * @brief Draw a circle
 * @param this_ The graphics instance on which to draw
 * @param gc The graphics context
 * @param p The coordinates of the center of the circle
 * @param r The radius of the circle
 *
 * @author Martin Schaller (04/2008)
 */
void Graphics::draw_circle(GraphicsContext *gc, Point2i p, int r) {
    struct point p_scaled = to_point(dpi_scale_point(p));
    m_graphicsInterface->draw_circle(&gc->get_context_interface(), &p_scaled, dpi_scale(r));
}

/**
 * FIXME
 * @param <>
 * @returns <>
 * @author Martin Schaller (04/2008)
 */
void Graphics::draw_rectangle(GraphicsContext *gc, Point2i p, int w, int h) {
    struct point p_scaled = to_point(dpi_scale_point(p));
    m_graphicsInterface->draw_rectangle(&gc->get_context_interface(), &p_scaled, dpi_scale(w), dpi_scale(h));
}

/**
 * @brief Draw a plain polygon on the display
 *
 * @param gc The graphics context
 * @param[in] pin Points forming the polygon
 */
void Graphics::draw_polygon(GraphicsContext *gc, std::span<const Point2i> pin) {
    PointList buffer;
    m_graphicsInterface->draw_polygon(&gc->get_context_interface(), dpi_scale_points(pin, buffer));
}

/**
 * @brief Draw a plain polygon with holes on the display
 *
 * @param gc The graphics context
 * @param[in] pin Points forming the outline of the polygon
 * @param holes The polygons to cut out
 */
void Graphics::draw_polygon_with_holes(
    GraphicsContext *gc, std::span<const Point2i> pin, const DisplayitemPolyHoles &holes) {
    if (m_dpi_factor == 1) {
        m_graphicsInterface->draw_polygon_with_holes(&gc->get_context_interface(), pin, holes);
        return;
    }
    PointList buffer;
    DisplayitemPolyHoles holes_scaled(holes.size());
    for (size_t i = 0; i < holes.size(); i++) dpi_scale_points(holes[i], holes_scaled[i]);
    m_graphicsInterface->draw_polygon_with_holes(
        &gc->get_context_interface(), dpi_scale_points(pin, buffer), holes_scaled);
}

void Graphics::draw_rectangle_rounded(GraphicsContext *gc, struct point *plu, int w, int h, int r, int fill) {
    // TODO: not implemented, currently there are no users
}

/**
 * FIXME
 * @param <>
 * @returns <>
 * @author Martin Schaller (04/2008)
 */
void Graphics::draw_text(
    GraphicsContext *gc1, GraphicsContext *gc2, graphics_font *font, QString &text, Point2i p, int dx, int dy) {
    struct point p_scaled = to_point(dpi_scale_point(p));
    m_graphicsInterface->draw_text(
        &gc1->get_context_interface(), gc2 ? &gc2->get_context_interface() : nullptr, font->priv.get(), text, &p_scaled,
        dx, dy);
}

/**
 * FIXME
 * @param <>
 * @returns <>
 * @author Martin Schaller (04/2008)
 */
void Graphics::get_text_bbox(graphics_font *font, QString &text, int dx, int dy, struct point *ret, int estimate) {
    m_graphicsInterface->get_text_bbox(font->priv.get(), text, dx, dy, ret, estimate);
    ret[0] = dpi_unscale_point(&(ret[0]));
    ret[1] = dpi_unscale_point(&(ret[1]));
    ret[2] = dpi_unscale_point(&(ret[2]));
    ret[3] = dpi_unscale_point(&(ret[3]));
}

/**
 * FIXME
 * @param <>
 * @returns <>
 * @author Martin Schaller (04/2008)
 */
void Graphics::overlay_disable(int disable) {
    m_disabled = disable;
    m_graphicsInterface->overlay_disable(disable);
}

int Graphics::is_disabled() { return m_disabled || (m_parent.has_value() && m_parent.value()->is_disabled()); }

/**
 * @brief Get the image of a pin, which stays in the cache for images
 *
 * @param size The diameter
 */
const graphics_image *Graphics::pin_image(const PlacePin &pin, int size) {
    std::unique_ptr<graphics_image> &image = (*m_image_cache)[QString("%1*%2").arg(pin.url()).arg(size)];
    if (!image) {
        image = std::make_unique<graphics_image>();
        image->width = image->height = size;
        image->hot = {size / 2, size / 2};
        image->priv = m_graphicsInterface->image_from(pin.image(dpi_scale(size)));
    }
    return image.get();
}

/**
 * FIXME
 * @param <>
 * @returns <>
 * @author Martin Schaller (04/2008)
 */
void Graphics::draw_image(GraphicsContext *gc, struct point *p, const graphics_image *img) {
    struct point p_scaled;
    p_scaled = dpi_scale_point(p);
    m_graphicsInterface->draw_image(&gc->get_context_interface(), &p_scaled, img->priv.get());
}

/**
 * FIXME
 * @param <>
 * @returns <>
 * @author Martin Schaller (04/2008)
 */
void Graphics::draw_image_warp(GraphicsContext *gc, Point2i p, const graphics_image *img) {
    struct point p_scaled = to_point(dpi_scale_point(p));
    m_graphicsInterface->draw_image_warp(&gc->get_context_interface(), &p_scaled, 1, img->priv.get());
}

// ##############################################################################################################
// # Description:
// # Comment:
// # Authors: Martin Schaller (04/2008)
// ##############################################################################################################
int Graphics::draw_drag(struct point *p) {
    struct point p_scaled;
    p_scaled = dpi_scale_point(p);
    m_graphicsInterface->draw_drag(&p_scaled);
    return 1;
}

void Graphics::background_gc(GraphicsContext *gc) { m_graphicsInterface->background_gc(&gc->get_context_interface()); }

void Graphics::set_layout(Layout *layout) {
    if (layout) {
        m_gcBackground.set_background(layout->getColor());
        m_gcBackground.set_foreground(layout->getColor());
        m_default_font = layout->getFont();
    }
    background_gc(&m_gcBackground);
}

void Graphics::draw_background() {
    draw_rectangle(&m_gcBackground, to_point2i(m_r.lu), m_r.rl.x - m_r.lu.x, m_r.rl.y - m_r.lu.y);
}

void Graphics::draw_no_map(Layout *layout) {
    GraphicsContext gc(*this);
    gc.set_foreground(layout->noMapColor());
    draw_rectangle(&gc, to_point2i(m_r.lu), m_r.rl.x - m_r.lu.x, m_r.rl.y - m_r.lu.y);
}

void Graphics::draw_land(const Transform &trans, Layout *layout, std::span<const PointList> area) {
    /* It can be as large as a country, and then the coordinates on the screen would be huge. The corners that this
     * makes are far outside. */
    const CoordRect visible = convert_area(trans.visibleArea(), trans.pro(), projection_mg);
    const int margin = std::max(visible.width(), visible.height()) / 2 + 100;
    const point_rect around{
        {visible.left - margin, visible.bottom - margin}, {visible.right + margin, visible.top + margin}};
    PointList clipped, outline;
    DisplayitemPolyHoles holes;
    for (const PointList &line : area) {
        const bool is_outline = &line == &area.front();
        graphics_clip_polygon(around, line, clipped);
        /* The line is open now if its first point was outside. What is behind the viewer is only cut off between
         * points that follow each other. */
        if (!clipped.empty() && clipped.front() != clipped.back()) clipped.push_back(clipped.front());
        PointList &result = is_outline ? outline : holes.emplace_back();
        trans.toScreen(projection_mg, clipped, result);
        if (result.empty() && is_outline) return;
        if (result.empty()) holes.pop_back();
    }
    if (outline.empty()) return;
    GraphicsContext gc(*this);
    gc.set_foreground(layout->getColor());
    draw_polygon_with_holes_clipped(&gc, outline, holes);
}

void Graphics::set_z_order(int z_order) { m_current_z_order = z_order; }

/**
 * @brief Shows the native on-screen keyboard or other input method
 *
 * This method is a wrapper around the respective method of the graphics plugin.
 *
 * The caller should populate the {@code kbd} argument with appropriate {@code mode} and {@code lang}
 * members so the graphics plugin can determine the best matching layout.
 *
 * If an input method is shown, the graphics plugin should try to select the configuration which best
 * matches the specified {@code mode}. For example, if {@code mode} specifies a numeric layout, the
 * graphics plugin should select a numeric keyboard layout (if available), or the equivalent for another
 * input method (such as setting stroke recognition to identify strokes as numbers). Likewise, when an
 * alphanumeric-uppercase mode is requested, it should switch to uppercase input.
 *
 * Implementations should, however, consider that Navit's internal keyboard allows the user to switch
 * modes at will (the only exception being degree mode) and thus must not "lock" the user into a limited
 * layout with no means to switch to a general-purpose one. For example, house number entry in an
 * address search dialog may default to numeric mode, but since some house numbers may contain
 * non-numeric characters, a pure numeric keyboard is suitable only if the user has the option to switch
 * to an alphanumeric layout.
 *
 * When multiple alphanumeric layouts are available, the graphics plugin should use the {@code lang}
 * argument to determine the best layout.
 *
 * When selecting an input method, preference should always be given to the default or last selected
 * input method and configuration if it matches the requested {@code mode} and {@code lang}.
 *
 * If the native input method is going to obstruct parts of Navit's UI, the graphics plugin should set
 * {@code kbd->w} and {@code kbd->h} to the height and width to the appropriate value in pixels. A value
 * of -1 indicates that the input method fills the entire available width or height of the space
 * available to Navit. On windowed platforms, where the on-screen input method and Navit's window may be
 * moved relative to each other as needed and can be displayed alongside each other, the graphics plugin
 * should report 0 for both dimensions.
 *
 * @param this_ The graphics instance
 * @param kbd The keyboard instance
 *
 * @return 1 if the native keyboard is going to be displayed, 0 if not, -1 if the method is not
 * supported by the plugin
 */
int Graphics::show_native_keyboard(struct graphics_keyboard *kbd) {
    int ret = m_graphicsInterface->show_native_keyboard(kbd);
    qCDebug(lcGraphics, "return %d", ret);
    return ret;
}

/**
 * @brief Hides the native on-screen keyboard or other input method
 *
 * This method is a wrapper around the respective method of the graphics plugin.
 *
 * A call to this function indicates that Navit no longer needs the input method and is about to reclaim
 * any screen real estate it may have previously reserved for the input method.
 *
 * On platforms that don't support overlapping windows this means that the on-screen input method should
 * be hidden, as it may otherwise obstruct parts of Navit's UI.
 *
 * On windowed platforms, where on-screen input methods can be displayed alongside Navit or moved around
 * as needed, the graphics driver should instead notify the on-screen method that it is no longer
 * expecting user input, allowing the input method to take the appropriate action.
 *
 * The graphics plugin must free any data it has stored in {@code kbd->gra_priv} and reset the pointer
 * to {@code nullptr} to indicate it has done so.
 *
 * The caller may free {@code kbd} after this function returns.
 *
 * @param this The graphics instance
 * @param kbd The keyboard instance
 *
 * @return True if the call was successfully passed to the plugin, false if the method is not supported
 * by the plugin
 */
int Graphics::hide_native_keyboard(struct graphics_keyboard *kbd) {
    m_graphicsInterface->hide_native_keyboard(kbd);
    return 1;
}

#include "core/attribute_type.h"
#include "core/street_flags.h"

/**
 * FIXME
 * @param <>
 * @returns <>
 * @author Martin Schaller (04/2008)
 */
void Graphics::label_line(
    GraphicsContext *fg, GraphicsContext *bg, graphics_font *font, std::span<const Point2i> points, QString &label) {
    int x, y, tl, tlm, th, thm, tlsq, l;
    float lsq;
    double dx, dy;
    struct point pb[5];

    get_text_bbox(font, label, 0x10000, 0x00, pb, 1);
    tl = (pb[2].x - pb[0].x);
    th = (pb[0].y - pb[1].y);

    tlm = tl * 32;
    thm = th * 36;
    tlsq = tlm * tlm;
    for (size_t i = 0; i + 1 < points.size(); i++) {
        dx = points[i + 1].x - points[i].x;
        dx *= 32;
        dy = points[i + 1].y - points[i].y;
        dy *= 32;
        lsq = dx * dx + dy * dy;
        if (lsq > tlsq) {
            l = static_cast<int>(sqrtf(lsq));
            x = points[i].x;
            y = points[i].y;
            if (dx < 0) {
                dx = -dx;
                dy = -dy;
                x = points[i + 1].x;
                y = points[i + 1].y;
            }
            x += (l - tlm) * dx / l / 64;
            y += (l - tlm) * dy / l / 64;
            x -= dy * thm / l / 64;
            y += dx * thm / l / 64;
            if (x < m_r.rl.x && x + tl > m_r.lu.x && y + tl > m_r.lu.y && y - tl < m_r.rl.y)
                draw_text(fg, bg, font, label, {x, y}, dx * 0x10000 / l, dy * 0x10000 / l);
        }
    }
}

/** Point at the given distance from `origin` along the direction `dx`, `dy` */
static Point2i offset_point(Point2i origin, navit_float dx, navit_float dy, navit_float distance) {
    return {static_cast<int>(origin.x + dx * distance), static_cast<int>(origin.y + dy * distance)};
}

void Graphics::display_draw_arrow(
    Point2i p, navit_float dx, navit_float dy, navit_float width, display_context *dc, int filled) {
    /* half the width in every direction */
    width /= 2;
    const Point2i start{
        static_cast<int>(p.x - dx * width + dy * width), static_cast<int>(p.y - dy * width - dx * width)};
    const Point2i end{static_cast<int>(p.x - dx * width - dy * width), static_cast<int>(p.y - dy * width + dx * width)};
    /* the last point closes the loop for filled arrows */
    const std::array<Point2i, 4> pnt = {start, p, end, start};

    if (filled)
        draw_polygon(dc->gc.get(), pnt);
    else
        draw_lines(dc->gc.get(), std::span(pnt).first(3));
}

/**
 * @brief draw arrows along a multi polygon line
 *
 * This function draws arrows along a multi polygon line, and scales the
 * arrows according to current view settings by interpolating sizes at
 * given arrow position,
 *
 * @param dc current drawing context
 * @param pnt points for this polyline
 * @param widths expected line width at the corresponding point
 * @param filled. True to draw filled arrows, false to draw only line arrows.
 */
void Graphics::display_draw_arrows(
    display_context *dc, std::span<const Point2i> pnt, std::span<const int> widths, int filled) {
    for (size_t i = 0; i + 1 < pnt.size(); i++) {
        /* get the X and Y size */
        navit_float dx = pnt[i + 1].x - pnt[i].x;
        navit_float dy = pnt[i + 1].y - pnt[i].y;
        navit_float dw = widths[i + 1] - widths[i];
        /* calculate the length of the way segment */
        const navit_float l = std::sqrt(dx * dx + dy * dy);
        if (l == 0) continue;
        /* calculate the vector per length */
        dx = dx / l;
        dy = dy / l;
        dw = dw / l;
        /* different behaviour for oneway arrows than for routing graph ones */
        if (filled) {
            if (l > (2 * widths[i])) {
                /* print arrow at middle point */
                const int w = widths[i] + dw * (l / 2);
                display_draw_arrow(offset_point(pnt[i], dx, dy, l / 2), dx, dy, w, dc, filled);
            }
            /* if line is quite long, print arrows at 1/4 and 3/4 length */
            if (l > (20 * widths[i])) {
                int w = widths[i] + dw * (l / 4);
                display_draw_arrow(offset_point(pnt[i], dx, dy, l / 4), dx, dy, w, dc, filled);
                w = widths[i + 1] - dw * (l / 4);
                display_draw_arrow(offset_point(pnt[i + 1], dx, dy, -l / 4), dx, dy, w, dc, filled);
            }
        }
        else {
            /*FIXME: what if line length was smaller than 15?*/
            /* print arrows 15 units from start and 15 units before end */
            display_draw_arrow(offset_point(pnt[i], dx, dy, 15), dx, dy, 20, dc, filled);
            display_draw_arrow(offset_point(pnt[i + 1], dx, dy, -15), dx, dy, 20, dc, filled);
        }
    }
}

void Graphics::display_draw_spike(Point2i p, navit_float dx, navit_float dy, navit_float width, display_context *dc) {
    const navit_float l = std::sqrt(dx * dx + dy * dy);
    const std::array<Point2i, 2> pnt = {p, offset_point(p, -dy / l, dx / l, width)};
    draw_lines(dc->gc.get(), pnt);
}

/**
 * @brief draw spikes along a multi polygon line
 *
 * This function draws spikes along a multi polygon line, and scales the
 * spikes according to current view settings by interpolating sizes at
 * given spike position,
 *
 * @param dc current drawing context
 * @param pnt points for this polyline
 * @param widths expected line width at the corresponding point
 * @param distance giving the distance between spikes
 */
void Graphics::display_draw_spikes(
    display_context *dc, std::span<const Point2i> pnt, std::span<const int> widths, int distance) {
    if (distance <= 0) return;
    for (size_t i = 0; i + 1 < pnt.size(); i++) {
        /* get the X and Y size */
        navit_float dx = pnt[i + 1].x - pnt[i].x;
        navit_float dy = pnt[i + 1].y - pnt[i].y;
        navit_float dw = widths[i + 1] - widths[i];
        /* calculate the length of the way segment */
        const navit_float l = std::sqrt(dx * dx + dy * dy);
        const int spike_count = l / distance;
        /* only draw if the segment is longer than one spike */
        if (l <= widths[i] || spike_count == 0) continue;
        /* calculate the vector per spike */
        dx = dx / spike_count;
        dy = dy / spike_count;
        dw = dw / spike_count;
        for (int a = 0; a < spike_count; a++) {
            const int w = widths[i] + dw * a;
            display_draw_spike(offset_point(pnt[i], dx, dy, a), dx, dy, w, dc);
        }
    }
}

struct wpoint {
    int x, y, w;
};

/** Where a point is relative to a rectangle, the flags can be combined (a corner is e.g. LEFT_OF | ABOVE) */
namespace {
/** On which side of a rectangle a point is. It is inside if there is none, and can be on two at a corner. */
enum class Side { Left = 1, Right = 2, Above = 4, Below = 8 };
Q_DECLARE_FLAGS(Sides, Side)
Q_DECLARE_OPERATORS_FOR_FLAGS(Sides)
}  // namespace

static Sides relative_pos(wpoint *p, struct point_rect *r) {
    Sides pos;
    if (p->x < r->lu.x)
        pos = Side::Left;
    else if (p->x > r->rl.x)
        pos = Side::Right;
    if (p->y < r->lu.y)
        pos |= Side::Above;
    else if (p->y > r->rl.y)
        pos |= Side::Below;
    return pos;
}

static void clip_line_endoint_to_rect_edge(
    wpoint *p, Sides rel_pos, int dx, int dy, int dw, struct point_rect *clip_rect) {
    // We must cast to float to avoid integer
    // overflow (i.e. undefined behaviour) at high
    // zoom levels.
    if (rel_pos.testFlag(Side::Left)) {
        p->y += (static_cast<float>(clip_rect->lu.x) - p->x) * dy / dx;
        p->w += (static_cast<float>(clip_rect->lu.x) - p->x) * dw / dx;
        p->x = clip_rect->lu.x;
    }
    else if (rel_pos.testFlag(Side::Right)) {
        p->y += (static_cast<float>(clip_rect->rl.x) - p->x) * dy / dx;
        p->w += (static_cast<float>(clip_rect->rl.x) - p->x) * dw / dx;
        p->x = clip_rect->rl.x;
    }
    else if (rel_pos.testFlag(Side::Above)) {
        p->x += (static_cast<float>(clip_rect->lu.y) - p->y) * dx / dy;
        p->w += (static_cast<float>(clip_rect->lu.y) - p->y) * dw / dy;
        p->y = clip_rect->lu.y;
    }
    else if (rel_pos.testFlag(Side::Below)) {
        p->x += (static_cast<float>(clip_rect->rl.y) - p->y) * dx / dy;
        p->w += (static_cast<float>(clip_rect->rl.y) - p->y) * dw / dy;
        p->y = clip_rect->rl.y;
    }
}

namespace {
/** What clip_line() has done with a line */
enum class Clip { Visible = 1, Start = 2, End = 4 };
Q_DECLARE_FLAGS(Clipped, Clip)
Q_DECLARE_OPERATORS_FOR_FLAGS(Clipped)
}  // namespace

/** @return Nothing if no part of the line is inside. Otherwise that it is visible, and which of its ends were moved. */
static Clipped clip_line(wpoint *p1, wpoint *p2, struct point_rect *clip_rect) {
    Clipped ret = Clip::Visible;
    int dx, dy, dw;
    Sides rel_pos1 = relative_pos(p1, clip_rect);
    if (rel_pos1) ret |= Clip::Start;
    Sides rel_pos2 = relative_pos(p2, clip_rect);
    if (rel_pos2) ret |= Clip::End;
    dx = p2->x - p1->x;
    dy = p2->y - p1->y;
    dw = p2->w - p1->w;
    while (rel_pos1 || rel_pos2) {
        if (rel_pos1 & rel_pos2) return {};
        clip_line_endoint_to_rect_edge(p1, rel_pos1, dx, dy, dw, clip_rect);
        rel_pos1 = relative_pos(p1, clip_rect);
        if (rel_pos1 & rel_pos2) return {};
        clip_line_endoint_to_rect_edge(p2, rel_pos2, dx, dy, dw, clip_rect);
        rel_pos2 = relative_pos(p2, clip_rect);
    }
    return ret;
}

/**
 * @brief Draw polyline on the display
 *
 * Polylines are a serie of lines connected to each other.
 *
 * @param gc The graphics context
 * @param[in] pa Points forming the line
 * @param[in] widths Widths matching the line starting from the corresponding @p pa (if all equal, all lines
 * will have the same width)
 * @param poly A boolean indicating whether the polyline should be closed to form a polygon (only the contour of this
 * polygon will be drawn)
 */
void Graphics::draw_polyline_clipped(
    GraphicsContext *gc, std::span<const Point2i> pa, std::span<const int> widths, int poly) {
    PointList points_to_draw;
    std::vector<int> widths_to_draw;
    draw_polyline_context ctx{};
    wpoint segment_start, segment_end;

    int r_width, r_height;
    struct point_rect r = m_r;

    r_width = r.rl.x - r.lu.x;
    r_height = r.rl.y - r.lu.y;

    // Expand clipping rect by 1/3 so wide, slanted lines do not
    // partially end before screen border.
    // Ideally we would expand by the line width here, but in 3D
    // mode the width is variable and needs clipping itself, so that
    // would get complicated. Anyway, 1/3 of screen size should be
    // enough...
    r.lu.x -= r_width / 3;
    r.lu.y -= r_height / 3;
    r.rl.x += r_width / 3;
    r.rl.y += r_height / 3;
    // Iterate over line segments, push them into points_to_draw
    // until we reach a completely invisible segment...
    for (size_t i = 1; i < pa.size(); i++) {
        segment_start = {pa[i - 1].x, pa[i - 1].y, widths[i - 1]};
        segment_end = {pa[i].x, pa[i].y, widths[i]};
        const Clipped clipped = clip_line(&segment_start, &segment_end, &r);
        if (clipped) {
            if ((i == 1) || clipped.testFlag(Clip::Start)) {
                points_to_draw.push_back({segment_start.x, segment_start.y});
                widths_to_draw.push_back(segment_start.w);
            }
            points_to_draw.push_back({segment_end.x, segment_end.y});
            widths_to_draw.push_back(segment_end.w);
        }
        if ((i == pa.size() - 1) || clipped.testFlag(Clip::End)) {
            // ... then draw the resulting polyline
            if (points_to_draw.size() > 1) {
                if (poly) {
                    /* a sharp bend can't be part of the same polygon, so every piece is drawn on its own */
                    draw_polyline_as_polygon(ctx, points_to_draw, widths_to_draw, [&](std::span<const Point2i> piece) {
                        draw_polygon(gc, piece);
                    });
                }
                else {
                    draw_lines(gc, points_to_draw);
                }
                points_to_draw.clear();
                widths_to_draw.clear();
            }
        }
    }
}

static bool is_inside(Point2i p, const struct point_rect &r, int edge) {
    switch (edge) {
        case 0:
            return p.x >= r.lu.x;
        case 1:
            return p.x <= r.rl.x;
        case 2:
            return p.y >= r.lu.y;
        case 3:
            return p.y <= r.rl.y;
        default:
            return false;
    }
}

static Point2i poly_intersection(Point2i p1, Point2i p2, const struct point_rect &r, int edge) {
    const int dx = p2.x - p1.x;
    const int dy = p2.y - p1.y;
    switch (edge) {
        case 0:
            return {r.lu.x, static_cast<int>(p1.y + (static_cast<float>(r.lu.x) - p1.x) * dy / dx)};
        case 1:
            return {r.rl.x, static_cast<int>(p1.y + (static_cast<float>(r.rl.x) - p1.x) * dy / dx)};
        case 2:
            return {static_cast<int>(p1.x + (static_cast<float>(r.lu.y) - p1.y) * dx / dy), r.lu.y};
        default:
            return {static_cast<int>(p1.x + (static_cast<float>(r.rl.y) - p1.y) * dx / dy), r.rl.y};
    }
}

void graphics_clip_polygon(const struct point_rect &r, std::span<const Point2i> in, PointList &out) {
    PointList temp;

    out.assign(in.begin(), in.end());
    /* clip all four directions of a rectangle, each one works on the result of the previous one */
    for (int edge = 0; edge < 4 && !out.empty(); edge++) {
        std::swap(temp, out);
        out.clear();

        Point2i last = temp.back();
        for (Point2i current : temp) {
            /* Add the crossing point if the current segment crosses the border. It's always calculated from outside
             * to inside, so shared edges of adjacent polygons are cut at the same point. */
            if (is_inside(current, r, edge)) {
                if (!is_inside(last, r, edge)) out.push_back(poly_intersection(last, current, r, edge));
                out.push_back(current);
            }
            else if (is_inside(last, r, edge)) {
                out.push_back(poly_intersection(current, last, r, edge));
            }
            last = current;
        }
    }
}

/**
 * @brief Draw the visible part of a plain polygon on the display
 *
 * @param gc The graphics context
 * @param[in] pin Points forming the polygon
 */
void Graphics::draw_polygon_clipped(GraphicsContext *gc, std::span<const Point2i> pin) {
    PointList clipped;
    graphics_clip_polygon(m_r, pin, clipped);
    if (!clipped.empty()) draw_polygon(gc, clipped);
}

/**
 * @brief Draw the visible part of a plain polygon with holes on the display
 *
 * @param gc The graphics context
 * @param[in] pin Points forming the outline of the polygon
 * @param holes The polygons to cut out
 */
void Graphics::draw_polygon_with_holes_clipped(
    GraphicsContext *gc, std::span<const Point2i> pin, const DisplayitemPolyHoles &holes) {
    PointList clipped;
    DisplayitemPolyHoles clipped_holes;

    graphics_clip_polygon(m_r, pin, clipped);
    if (clipped.empty()) return;

    clipped_holes.reserve(holes.size());
    for (const PointList &hole : holes) {
        PointList buffer;
        graphics_clip_polygon(m_r, hole, buffer);
        if (!buffer.empty()) clipped_holes.push_back(std::move(buffer));
    }
    draw_polygon_with_holes(gc, clipped, clipped_holes);
}

graphics_font *Graphics::get_font(int size) {
    size = std::clamp<int>(size, 0, m_fonts.size() - 1);
    if (!m_fonts[size]) m_fonts[size] = font_new(size * m_font_size, 0);
    return m_fonts[size].get();
}

/**
 * @brief Get the path of a file that is part of the resources of Navit
 *
 * @param name Name of the file. May contain variables, and can be a path to use a file outside of `directory`.
 * @param directory The directory of the resource in the shared directory of Navit
 */
static QString resource_path(QString name, const QString &directory) {
    if (name.contains("$")) name = NavitPaths::expand(name).first();
    if (name.contains("/")) return name;
#ifdef HAVE_API_ANDROID
    if (directory == "icons") return "res/drawable/" + name;
#endif
    return QString("%1/%2/%3").arg(qEnvironmentVariable("NAVIT_SHAREDIR"), directory, name);
}

QString Graphics::icon_path(QString icon) { return resource_path(icon, "icons"); }

QString Graphics::texture_path(QString &texture) { return resource_path(texture, "textures"); }

/**
 * @brief Draw a multi-line text next to a specified point @p pref
 *
 * @param gra The graphics instance on which to draw
 * @param fg The graphics color to use to draw the text
 * @param bg The graphics background color to use to draw the text
 * @param font The font to use to draw the text
 * @param pref The position to draw the text (draw at the right and vertically aligned relatively to this point)
 * @param label The text to draw (may contain '\n' for multiline text, if so lines will be stacked vertically)
 * @param line_spacing The delta between each line (set its value at to least the font text size, to be readable)
 */
void Graphics::multiline_label_draw(
    GraphicsContext *fg, GraphicsContext *bg, graphics_font *font, struct point pref, QString &label,
    int line_spacing) {
    const int max_lines = 10;
    QStringList label_lines = label.split("\n");
    if (label_lines.size() > max_lines) { /* Does label_nblines overflows the number of entries in array label_lines? */
        qCWarning(
            lcGraphics, "Too many lines (%d) in label, truncating to %d", static_cast<int>(label_lines.size()),
            max_lines);
        label_lines.resize(max_lines);
    }
    /* Horizontally, we position the label next to the specified point (on the right handside) */
    /* Vertically, we center the text with respect to specified point */
    Point2i p{pref.x + 1, pref.y - (static_cast<int>(label_lines.size()) * line_spacing) / 2};

    /* Parse all stored lines, and display them */
    for (QString line : label_lines) {
        draw_text(fg, bg, font, line, p, 0x10000, 0);
        p.y += line_spacing;
    }
}

/**
 * @brief Transform the coordinates of a set of polygon holes
 *
 * @param trans transformation to be used
 * @param pro projection to be used
 * @param in holes to transform
 * @param out receives the transformed holes
 * @param mindist minimal distance between points
 */
void Graphics::displayitem_transform_holes(
    const Transform &trans, enum projection pro, const DisplayitemPolyHoles &in, DisplayitemPolyHoles &out,
    int mindist) {
    out.resize(in.size());
    for (size_t i = 0; i < in.size(); i++) trans.toScreen(pro, in[i], out[i], mindist);
}

void Graphics::displayitem_draw_polygon(
    display_context *dc, std::span<const Point2i> pa, const DisplayitemPolyHoles &holes) {
    LayoutPolygon *contextPolygon = static_cast<LayoutPolygon *>(dc->element);
    /* Set texture if any, and supported by graphics */
    if (!contextPolygon->getSrc().isEmpty()) {
        QString path = texture_path(contextPolygon->getSrc());
        const graphics_image *texture = image_new_scaled_rotated(
            path, contextPolygon->getW(), contextPolygon->getH(), contextPolygon->getRotation());
        if (texture) dc->gc->set_texture(texture);
    }
    if (!holes.empty())
        draw_polygon_with_holes_clipped(dc->gc.get(), pa, holes);
    else
        draw_polygon_clipped(dc->gc.get(), pa);
}

void Graphics::displayitem_draw_polyline(
    display_context *dc, LayoutPolyline *element, std::span<const Point2i> pa, std::span<int> widths) {
    dc->gc->set_linewidth(1);
    if (element->getWidth() > 0 && element->getDash().size() > 0)
        dc->gc->set_dashes(element->getWidth(), element->getOffset(), element->getDash());
    for (int &width : widths) width = std::max(width, 2);
    draw_polyline_clipped(dc->gc.get(), pa, widths, element->getWidth() > 1);
}

/**
 * @brief Get the context for the outline of a text
 *
 * @return The context, `nullptr` for a text without outline
 */
static GraphicsContext *text_background(display_context *dc, const QColor &color) {
    if (!dc->gc_background && color.isValid()) {
        dc->gc_background = std::make_unique<GraphicsContext>(*dc->gra);
        dc->gc_background->set_foreground(color);
    }
    return dc->gc_background.get();
}

void Graphics::displayitem_draw_circle(displayitem *di, display_context *dc, LayoutCircle *element, Point2i center) {
    if (element->getWidth() > 1) dc->gc->set_linewidth(element->getWidth());
    draw_circle(dc->gc.get(), center, element->getRadius());
    if (element->getTextSize()) {
        graphics_font *font = get_font(element->getTextSize());
        GraphicsContext *gc_background = text_background(dc, element->getBackgroundColor());
        if (font) {
            struct point p;
            /* Set p to the center of the circle */
            p.x = center.x + (element->getRadius() / 2);
            p.y = center.y + (element->getRadius() / 2);
            /* The name would be on the pin otherwise. It is beside the middle of the pin, like in the GPU map. */
            if (const auto pin = dc->pin_radius.find(di->item.type); pin != dc->pin_radius.end()) {
                p.x = std::max(p.x, center.x + pin->second + 1);
                p.y += element->getTextSize() + 1;
            }
            multiline_label_draw(dc->gc.get(), gc_background, font, p, di->label, element->getTextSize() + 1);
        }
        else
            qCCritical(lcGraphics, "Failed to get font with size %d", element->getTextSize());
    }
}

void Graphics::displayitem_draw_text(
    displayitem *di, display_context *dc, LayoutText *element, std::span<const Point2i> coords) {
    graphics_font *font = get_font(element->getTextSize());
    GraphicsContext *gc_background = text_background(dc, element->getBackgroundColor());
    if (font)
        label_line(dc->gc.get(), gc_background, font, coords, di->label);
    else
        qCCritical(lcGraphics, "Failed to get font with size %d", element->getTextSize());
}

void Graphics::displayitem_draw_icon(
    displayitem *di, display_context *dc, LayoutIcon *element, Point2i pos, Layout *layout) {
    const graphics_image *img = dc->img;
    if (!img || di->item.type.isCustomPoi()) {
        int icon_width = element->getW();
        int icon_height = element->getH();
        QString path;
        /* get the standard icon size out of the layout if unset */
        if (layout) {
            if (icon_height == -1) icon_height = layout->getIconH();
            if (icon_width == -1) icon_width = layout->getIconW();
        }
        if (di->item.type.isCustomPoi()) {
            /* the source of the layout may refer to the one of the item */
            QString icon = element->getSrc();
            if (icon.isEmpty())
                icon = di->icon_src;
            else
                icon.replace("%s", di->icon_src);
            path = icon_path(icon);
        }
        else
            path = icon_path(element->getSrc());
        img = image_new_scaled_rotated(path, icon_width, icon_height, element->getRotation());
        dc->img = img;
    }
    if (img) {
        struct point p;
        if (element->getX() != -1 || element->getY() != -1) {
            p.x = pos.x - element->getX();
            p.y = pos.y - element->getY();
        }
        else {
            p.x = pos.x - img->hot.x;
            p.y = pos.y - img->hot.y;
        }
        draw_image(&m_gcBackground, &p, img);
    }
}

/** @brief Draw the pin for a kind of place, see place_pins.h */
void Graphics::displayitem_draw_pin(
    displayitem *di, display_context *dc, LayoutIcon *element, Point2i pos, Layout *layout) {
    if (!dc->img) {
        if (!layout) return;
        const PlaceIcons &icons = PlaceIcons::instance();
        const std::optional<PlacePin> pin = icons.pin(di->item.type, icons.colors(*layout));
        if (!pin) return;
        dc->img = pin_image(*pin, pin->size(layout->iconSize(*element)));
        dc->pin_radius[di->item.type] = dc->img->width / 2;
    }
    struct point p = {pos.x - dc->img->hot.x, pos.y - dc->img->hot.y};
    draw_image(&m_gcBackground, &p, dc->img);
}

void Graphics::displayitem_draw_image(displayitem *di, display_context *dc, Point2i pos) {
    // The first one should be the image path???
    const graphics_image *img = image_new_scaled_rotated(di->label, IMAGE_W_H_UNSET, IMAGE_W_H_UNSET, 0);
    if (img) draw_image_warp(&m_gcBackground, pos, img);
}

/** Every layout has its own colour for a type. It is opaque, the parts of a line would be seen where they overlap. */
static QColor muted_color(const QColor &color) {
    const auto mix = [](int part) { return (part * 2 + 0x80 * 3) / 5; };
    return QColor(mix(color.red()), mix(color.green()), mix(color.blue()), color.alpha());
}

/** Whether an element is drawn along a line, which is the border of an area */
static bool is_along_line(LayoutElementType type) {
    return type == LayoutElementType::Polyline || type == LayoutElementType::Text ||
           type == LayoutElementType::Arrows || type == LayoutElementType::Spikes;
}

/**
 * @brief Draw items with one element of the layout
 *
 * This function will invoke the appropriate draw primitive depending on the type of the element to draw
 *
 * @param items The items to draw, the last one is drawn first
 * @param layout current layout for getting defaults and underground alpha
 * @param dc The display_context to use to draw items. Its element has to be set.
 */
void Graphics::displayitems_draw(std::span<displayitem> items, Layout *layout, display_context *dc) {
    LayoutItemGraphElement *element = dc->element;
    QColor foreground = element->getColor();

    /* buffers for the transformed coordinates, reused for all items */
    DisplayitemPolyHoles t_holes;
    PointList t_coords;
    std::vector<int> width;

    dc->gc = std::make_unique<GraphicsContext>(*this);
    dc->gc->set_foreground(element->getColor());
    dc->gc_background.reset();
    dc->img = nullptr;

    for (displayitem &item : std::views::reverse(items)) {
        displayitem *di = &item;
        int mindist = dc->mindist;

        di->z_order = ++(m_current_z_order);

        /* Skip elements that are to be drawn on oneway streets only
         * if street is not oneway or roundabout */
        if ((element->getOneway()) && ((!(di->flags & AF_ONEWAY)) || (di->flags & AF_ROUNDABOUT))) {
            continue;
        }

        /* If the element id flagged AF_UNDERGROUND, we apply predefined transparenc to it if
         * it's not the text. */
        QColor color = di->muted ? muted_color(element->getColor()) : element->getColor();
        if ((di->flags & AF_UNDERGROUND) && (dc->element->getType() != LayoutElementType::Text))
            color.setAlpha(layout ? layout->getUndergroundAlpha() : UNDERGROUND_ALPHA_);
        if (color != foreground) {
            dc->gc->set_foreground(color);
            foreground = color;
        }

        /* there is no line where an area was cut, it is only filled up to there */
        const CutBorder *border = di->border && is_along_line(element->getType()) ? &*di->border : nullptr;
        displayitem_transform_holes(*dc->trans, dc->pro, border ? border->holes : di->holes, t_holes, mindist);

        if (dc->type == type_poly_water_tiled) mindist = 0;

        int element_width = 0;
        switch (element->getType()) {
            case LayoutElementType::Polyline:
                element_width = static_cast<LayoutPolyline *>(element)->getWidth();
                break;
            case LayoutElementType::Arrows:
                element_width = static_cast<LayoutArrows *>(element)->getWidth();
                break;
            case LayoutElementType::Spikes:
                element_width = static_cast<LayoutSpikes *>(element)->getWidth();
                break;
            default:
                break;
        }
        const std::span<const PointList> lines =
            border ? std::span<const PointList>(border->outline) : std::span(&di->coords, 1);
        for (const PointList &line : lines) {
            dc->trans->toScreen(dc->pro, line, t_coords, mindist, element_width, &width);
            /* completely behind the view plane */
            if (t_coords.empty()) continue;

            switch (element->getType()) {
                case LayoutElementType::Polygon:
                    displayitem_draw_polygon(dc, t_coords, t_holes);
                    break;
                case LayoutElementType::Polyline:
                    displayitem_draw_polyline(dc, static_cast<LayoutPolyline *>(element), t_coords, width);
                    break;
                case LayoutElementType::Circle:
                    displayitem_draw_circle(di, dc, static_cast<LayoutCircle *>(element), t_coords.front());
                    break;
                case LayoutElementType::Text:
                    displayitem_draw_text(di, dc, static_cast<LayoutText *>(element), t_coords);
                    break;
                case LayoutElementType::Icon: {
                    auto *icon = static_cast<LayoutIcon *>(element);
                    if (icon->isPin(di->item.type))
                        displayitem_draw_pin(di, dc, icon, t_coords.front(), layout);
                    else
                        displayitem_draw_icon(di, dc, icon, t_coords.front(), layout);
                    break;
                }
                case LayoutElementType::Image:
                    displayitem_draw_image(di, dc, t_coords.front());
                    break;
                case LayoutElementType::Arrows:
                    display_draw_arrows(dc, t_coords, width, element->getOneway());
                    break;
                case LayoutElementType::Spikes:
                    display_draw_spikes(dc, t_coords, width, static_cast<LayoutSpikes *>(element)->getDistance());
                    break;
                case LayoutElementType::Point:
                    qCWarning(lcGraphics) << "Can't draw point";
                    break;
            }
        }
        if (element->getType() == LayoutElementType::Text) {
            for (const PointList &hole : t_holes)
                displayitem_draw_text(di, dc, static_cast<LayoutText *>(element), hole);
        }
    }
}

void Graphics::draw_itemgra(LayoutItemGraph *itemGraph, const Transform &t, char *label) {
    display_context dc{};
    displayitem di;

    di.item.type = type_none;
    di.label = QString(label);
    dc.gra = this;
    dc.pro = projection_screen;
    dc.trans = &t;
    dc.type = type_none;
    for (const std::unique_ptr<LayoutItemGraphElement> &owned : itemGraph->getElements()) {
        LayoutItemGraphElement *element = owned.get();
        const QVector<Point2i> &coords = element->getCoords();
        if (coords.isEmpty())
            di.coords.assign(1, Point2i{});
        else
            di.coords.assign(coords.begin(), coords.end());
        dc.element = element;
        displayitems_draw({&di, 1}, nullptr, &dc);
    }
}

/**
 * @brief get display resolution in DPI
 * This method returns the native display density in DPI
 * @param gra graphics handle
 * @returns dpi value. May be fraction therefore double.
 */
navit_float Graphics::get_dpi() { return m_graphicsInterface->get_dpi(); }

int Graphics::get_dpi_factor() { return m_dpi_factor; }
#pragma region GraphicsContext

/**
 * Create a new graphics context.
 * @param gra associated graphics object for the new context
 * @returns new graphics context
 * @author Martin Schaller (04/2008)
 */
GraphicsContext::GraphicsContext(Graphics &graphics)
    : m_graphics(graphics), m_contextInterface(graphics.get_factory().new_graphics_context()) {}

/**
 * Set foreground color.
 * @param gc graphics context to set color for
 * @param c color to set
 * @author Martin Schaller (04/2008)
 */
void GraphicsContext::set_foreground(const QColor &c) { m_contextInterface->set_foreground(c); }

/**
 * FIXME
 * @param <>
 * @returns <>
 * @author Martin Schaller (04/2008)
 */
void GraphicsContext::set_background(const QColor &c) { m_contextInterface->set_background(c); }

/**
 * Set textured background to current graphics context.
 * @param gc Graphics context handle
 * @param img Allocated image
 * @returns void
 * @author metalstrolch (04/2020)
 */
void GraphicsContext::set_texture(const graphics_image *img) {
    m_contextInterface->set_texture(img ? img->priv.get() : nullptr);
}

/**
 * FIXME
 * @param <>
 * @returns <>
 * @author Martin Schaller (04/2008)
 */
void GraphicsContext::set_linewidth(int width) { m_contextInterface->set_linewidth(m_graphics.dpi_scale(width)); }

/**
 * FIXME
 * @param <>
 * @returns <>
 * @author Martin Schaller (04/2008)
 */
void GraphicsContext::set_dashes(int width, int offset, QVector<int> &dashes) {
    int a;
    std::vector<unsigned char> scaled_dashes(dashes.size());
    for (a = 0; a < dashes.size(); a++) {
        scaled_dashes[a] = m_graphics.dpi_scale(dashes[a]);
    }
    m_contextInterface->set_dashes(
        m_graphics.dpi_scale(width), m_graphics.dpi_scale(offset), scaled_dashes.data(), dashes.size());
}

NavitGraphicsContextInterface &GraphicsContext::get_context_interface() { return *m_contextInterface; }
#pragma endregion