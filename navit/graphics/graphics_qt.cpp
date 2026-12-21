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

#include <glib.h>
#ifdef HAVE_UNISTD_H
#include <unistd.h>
#endif
extern "C" {
#include "config.h"
#include "item.h" /* needs to be first, as attr.h depends on it */

#include "callback.h"
#include "debug.h"
#include "event.h"

#include "point.h" /* needs to be before graphics.h */
#include "transform.h"

#include "plugin.h"
#include "window.h"
}

#include "event_qt.h"
#include "graphics_qt.h"
// #include <QDBusConnection>
// #include <QDBusInterface>
#include <QFile>
#include <QFont>
#include <QGuiApplication>
#include <QPainter>
#include <QPainterPath>
#include <QImage>
#include <QScreen>
#include <QSvgRenderer>

#include "QNavitQuick_2.h"
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickWindow>
#include <QElapsedTimer>

#if defined(WINDOWS) || defined(WIN32) || defined(HAVE_API_WIN32_CE)
#include <windows.h>
#endif

#include "gui/navitpoimodel.h"
#include "gui/navitrecentsmodel.h"
#include "gui/navitfavouritesmodel.h"
#include "gui/navitsearchmodel.h"
#include "gui/navitroute.h"
#include "gui/navitlayoutsmodel.h"
#include "gui/navitlayersmodel.h"
#include "gui/navitvehiclesmodel.h"
#include "gui/navitmapsmodel.h"

struct graphics_font_priv {
    QFont *font;
};

static void image_destroy(struct graphics_image_priv *img) {
    //    dbg(lvl_debug, "enter");
    delete img;
}

struct graphics_image_methods image_methods = {image_destroy};

#if HAVE_FREETYPE
static bool setup_freetype(bool is_root) {
    if (is_root) {
        struct font_priv *(*font_freetype_new)(void *meth);
        /* get font plugin if present */
        font_freetype_new = (struct font_priv * (*)(void *)) plugin_get_category(plugin_category_font, "freetype");
        if (!font_freetype_new) {
            dbg(lvl_error, "no freetype");
            return NULL;
        }
        m_font_freetype_new = font_freetype_new;
        font_freetype_new(&m_freetype_methods);
        meth->font_new =
            (struct graphics_font_priv * (*)(struct graphics_priv *, struct graphics_font_methods *, char *, int, int))
                m_freetype_methods.font_new;
        meth->get_text_bbox = (void (*)(
            struct graphics_priv *, struct graphics_font_priv *, char *, int, int, struct point *,
            int))m_freetype_methods.get_text_bbox;
    }
    else {
        if (m_font_freetype_new) {
            m_font_freetype_new = m_font_freetype_new;
            m_font_freetype_new(&m_freetype_methods);
            meth->font_new = (struct graphics_font_priv * (*)(struct graphics_priv *, struct graphics_font_methods *,
                                                              char *, int, int)) m_freetype_methods.font_new;
            meth->get_text_bbox = (void (*)(
                struct graphics_priv *, struct graphics_font_priv *, char *, int, int, struct point *,
                int))m_freetype_methods.get_text_bbox;
        }
    }
}
#endif

GraphicsQt::GraphicsQt(NavitInterface &navit, callback_list *cbl, QObject *parent)
    : QObject(parent), m_parent(nullptr), m_root(*this), m_callbacks(cbl), m_size(200, 200) {
    qDebug() << "graphics_qt_new";

    /* no event system requested by config. Default to our own */
    if (!event_request_system("qt", "graphics_qt")) {
        qFatal("Unable to request default event system for graphics_qt");
        return;
    }

    m_navitInstance = std::make_unique<NavitInstance>(navit, *this);
    qmlRegisterSingletonInstance("Navit", 1, 0, "Navit", m_navitInstance.get());
    // Navit is told about the size as soon as the map is added to a window, see QNavitQuick_2::requestResize
}

GraphicsQt::GraphicsQt(point p, int w, int h, int wraparound, NavitGraphicsInterface &parent)
    : m_parent(&dynamic_cast<GraphicsQt &>(parent)),
      m_root(m_parent->m_root),
      m_callbacks(m_parent->m_callbacks),
      m_size(w, h),
      m_position(p.x, p.y) {
    qDebug() << "graphics_qt_new::overlay";
    m_parent->overlay_add(*this);

#if HAVE_FREETYPE
    setup_freetype(false);
#endif
}

GraphicsQt::~GraphicsQt() {
#if HAVE_FREETYPE
    m_freetype_methods.destroy();
#endif
    if (m_parent)
        m_parent->overlay_remove(*this);
    else
        stop_render_thread();
}

void GraphicsQt::overlay_add(GraphicsQt &overlay) {
    QMutexLocker locker(&m_root.m_frame_mutex);
    m_overlays.append(&overlay);
}

void GraphicsQt::overlay_remove(GraphicsQt &overlay) {
    QMutexLocker locker(&m_root.m_frame_mutex);
    m_overlays.removeOne(&overlay);
}

void GraphicsQt::collect_overlays(QList<GraphicsFrame::Overlay> &overlays) const {
    for (const GraphicsQt *overlay : m_overlays) {
        if (overlay->m_disable) continue;
        overlays.append({overlay->m_front, overlay->m_front_position});
        overlay->collect_overlays(overlays);
    }
}

GraphicsFrame GraphicsQt::frame() const {
    QMutexLocker locker(&m_root.m_frame_mutex);
    GraphicsFrame frame{m_front, m_front_background, {}};
    /* disable on root pane disables ALL overlays (for drag of background) */
    if (!m_disable) collect_overlays(frame.overlays);
    return frame;
}

void GraphicsQt::run_on_render_thread(std::function<void()> task, bool wait) { qt_event_run(std::move(task), wait); }

void GraphicsQt::post_to_render_thread(std::function<void()> task) { qt_event_post(std::move(task)); }

void GraphicsQt::stop_render_thread() { qt_event_stop(); }

struct graphics_image_priv *GraphicsQt::image_new(
    struct graphics_image_methods *meth, QString &path, int *w, int *h, struct point *hot, int rotation) {
    struct graphics_image_priv *image_priv;
    //        dbg(lvl_debug,"enter %s, %d %d", path, *w, *h);
    if (path[0] == 0) {
        dbg(lvl_debug, "Refuse to load image without path");
        return NULL;
    }
    QString key(path);
    QString renderer_key(key);
    int index = key.lastIndexOf(".");
    QString extension;
    if (index > 0) {
        extension = key.right(index);
    }
    QFile imagefile(key);
    if (!imagefile.exists()) {
        /* file doesn't exit. Either navit wants us to guess file name by
         * ommitting exstension, or the file does really not exist.
         */
        if (extension != "") {
            /*file doesn't exist. give up */
            qWarning() << "File does not exist: " << path;
            return NULL;
        }
        else {
            /* add ".svg" for renderer to try .svg file first in renderer */
            dbg(lvl_debug, "Guess extension on %s", path.toLocal8Bit().data());
            renderer_key += ".svg";
        }
    }
    image_priv = new graphics_image_priv;
    *meth = image_methods;

    /* check if this can be rendered */
    if (renderer_key.endsWith("svg")) {
        QSvgRenderer renderer(renderer_key);
        if (renderer.isValid()) {
            dbg(lvl_debug, "render %s", path.toLocal8Bit().data());
            /* try to render this */
            /* assume "standard" size if size is not given */
            if (*w <= 0) *w = renderer.defaultSize().width();
            if (*h <= 0) *h = renderer.defaultSize().height();
            image_priv->image = QImage(*w, *h, QImage::Format_ARGB32_Premultiplied);
            image_priv->image.fill(Qt::transparent);
            QPainter painter(&image_priv->image);
            renderer.render(&painter);
        }
    }

    if (image_priv->image.isNull()) {
        /*cannot be rendered. try to load it */
        dbg(lvl_debug, "cannot render %s", path.toLocal8Bit().data());
        image_priv->image = QImage(key).convertToFormat(QImage::Format_ARGB32_Premultiplied);
    }

    /* check if we got image */
    if (image_priv->image.isNull()) {
        delete image_priv;
        return NULL;
    }

    /* check if we need to scale this */
    if (*w > 0 && *h > 0 && image_priv->image.size() != QSize(*w, *h)) {
        dbg(lvl_debug, "scale image %s, %d->%d,%d->%d", path.toLocal8Bit().data(), image_priv->image.width(), *w,
            image_priv->image.height(), *h);
        image_priv->image = image_priv->image.scaled(*w, *h, Qt::IgnoreAspectRatio, Qt::FastTransformation);
    }

    *w = image_priv->image.width();
    *h = image_priv->image.height();
    //        dbg(lvl_debug, "Got (%d,%d)", *w,*h);
    if (hot) {
        hot->x = *w / 2;
        hot->y = *h / 2;
    }

    return image_priv;
}

static QPolygon to_polygon(std::span<const Point2i> points) {
    QPolygon polygon;
    polygon.reserve(points.size());
    for (Point2i p : points) polygon.append(QPoint(p.x, p.y));
    return polygon;
}

void GraphicsQt::draw_lines(NavitGraphicsContextInterface *gc, std::span<const Point2i> points) {
    GraphicsContextQt *context = dynamic_cast<GraphicsContextQt *>(gc);
    if (!m_painter) return;

    m_painter->setPen(context->pen());
    m_painter->drawPolyline(to_polygon(points));
}

void GraphicsQt::draw_polygon(NavitGraphicsContextInterface *gc, std::span<const Point2i> points) {
    GraphicsContextQt *context = dynamic_cast<GraphicsContextQt *>(gc);
    if (!m_painter) return;

    m_painter->setPen(context->pen());
    m_painter->setBrush(context->brush());
    m_painter->drawPolygon(to_polygon(points));
}

void GraphicsQt::draw_polygon_with_holes(
    NavitGraphicsContextInterface *gc, std::span<const Point2i> outline, std::span<const PointList> holes) {
    GraphicsContextQt *context = dynamic_cast<GraphicsContextQt *>(gc);
    if (!m_painter) return;
    m_painter->setPen(context->pen());
    m_painter->setBrush(context->brush());

    QPainterPath path;
    path.addPolygon(to_polygon(outline));
    path.closeSubpath();

    QPainterPath inner;
    for (const PointList &hole : holes) {
        inner.addPolygon(to_polygon(hole));
        inner.closeSubpath();
    }
    if (!holes.empty()) path = path.subtracted(inner);

    m_painter->drawPath(path);
}

void GraphicsQt::draw_rectangle(NavitGraphicsContextInterface *gc, struct point *p, int w, int h) {
    //	dbg(lvl_debug,"gr=%p gc=%p %d,%d,%d,%d", gr, gc, p->x, p->y, w, h);
    GraphicsContextQt *context = dynamic_cast<GraphicsContextQt *>(gc);
    if (!m_painter) return;
    m_painter->fillRect(p->x, p->y, w, h, context->brush());
}

void GraphicsQt::draw_circle(NavitGraphicsContextInterface *gc, struct point *p, int r) {
    //        dbg(lvl_debug,"enter gr=%p, gc=%p, (%d,%d) r=%d", gr, gc, p->x, p->y, r);
    GraphicsContextQt *context = dynamic_cast<GraphicsContextQt *>(gc);
    if (!m_painter) return;
    m_painter->setPen(context->pen());
    m_painter->drawArc(p->x - r / 2, p->y - r / 2, r, r, 0, 360 * 16);
}

/**
 * @brief	Render given text
 * @param	gr	own private context
 * @param	fg	foreground drawing context (for color)
 * @param	bg	background drawing context (for color)
 * @param	font	font context to use (allocated by font_new)
 * @param	text	String to calculate bbox for
 * @param	p	offset on gr context to place this text.
 * @param	dx	transformation matrix (16.16 fixpoint)
 * @param	dy	transformation matrix (16.16 fixpoint)
 *
 * Renders given text on gr surface. Draws nice contrast outline around text.
 */
void GraphicsQt::draw_text(
    NavitGraphicsContextInterface *fg, NavitGraphicsContextInterface *bg, struct graphics_font_priv *font,
    QString &text, struct point *p, int dx, int dy) {
    dbg(lvl_debug, "enter gr=%p, fg=%p, bg=%p pos(%d,%d) d(%d, %d) %s", this, fg, bg, p->x, p->y, dx, dy,
        text.toLocal8Bit().data());

    GraphicsContextQt *fgContext = dynamic_cast<GraphicsContextQt *>(fg);
    // GraphicsContextQt *bgContext = dynamic_cast<GraphicsContextQt *>(bg);
    if (!m_painter) return;
#if HAVE_FREETYPE
    struct font_freetype_text *t;
    struct font_freetype_glyph *g, **gp;
    QColor transparent = {0x0000, 0x0000, 0x0000, 0x0000};
    QColor fgc;
    QColor bgc;
    QColor temp;

    int i, x, y;

    if (!font) return;
    /* extract colors */
    fgc.r = fg->pen->color().red() << 8;
    fgc.g = fg->pen->color().green() << 8;
    fgc.b = fg->pen->color().blue() << 8;
    fgc.a = fg->pen->color().alpha() << 8;
    if (bg != nullptr) {
        bgc.r = bg->pen->color().red() << 8;
        bgc.g = bg->pen->color().green() << 8;
        bgc.b = bg->pen->color().blue() << 8;
        bgc.a = bg->pen->color().alpha() << 8;
    }
    else {
        bgc = transparent;
    }

    t = m_freetype_methods.text_new(text, (struct font_freetype_font *)font, dx, dy);
    x = p->x << 6;
    y = p->y << 6;
    gp = t->glyph;
    i = t->glyph_count;
    if (bg) {
        while (i-- > 0) {
            g = *gp++;
            if (g->w && g->h) {
                unsigned char *data;
                QImage img(g->w + 2, g->h + 2, QImage::Format_ARGB32_Premultiplied);
                data = img.bits();
                m_freetype_methods.get_shadow(g, (unsigned char *)data, img.bytesPerLine(), &bgc, &transparent);

                painter->drawImage(((x + g->x) >> 6) - 1, ((y + g->y) >> 6) - 1, img);
            }
            x += g->dx;
            y += g->dy;
        }
    }
    x = p->x << 6;
    y = p->y << 6;
    gp = t->glyph;
    i = t->glyph_count;
    while (i-- > 0) {
        g = *gp++;
        if (g->w && g->h) {
            unsigned char *data;
            QImage img(g->w, g->h, QImage::Format_ARGB32_Premultiplied);
            data = img.bits();
            m_freetype_methods.get_glyph(g, (unsigned char *)data, img.bytesPerLine(), &fgc, &bgc, &transparent);
            painter->drawImage((x + g->x) >> 6, (y + g->y) >> 6, img);
        }
        x += g->dx;
        y += g->dy;
    }
    m_freetype_methods.text_destroy(t);
#else
    qreal m_dx = ((qreal)dx) / 65536.0;
    qreal m_dy = ((qreal)dy) / 65536.0;
    QTransform sav = m_painter->worldTransform();
    QTransform m(m_dx, m_dy, -m_dy, m_dx, p->x, p->y);
    m_painter->setWorldTransform(m, TRUE);
    m_painter->setFont(*font->font);

    QPen outline;
    QPainterPath path;
    // outline.setColor(bgContext->pen().color());
    // TODO: find an universal way for setting this
    outline.setColor(QColor(0, 0, 0, 200));
    outline.setWidth(3);
    m_painter->setPen(outline);
    path.addText(0, 0, *font->font, text);
    m_painter->drawPath(path);

    // Paint fg
    m_painter->setPen(fgContext->pen());
    m_painter->drawText(0, 0, text);

    m_painter->setWorldTransform(sav);
#endif
}

void GraphicsQt::draw_image(NavitGraphicsContextInterface *fg, struct point *p, struct graphics_image_priv *img) {
    //        dbg(lvl_debug,"enter");
    if (m_painter != nullptr)
        m_painter->drawImage(p->x, p->y, img->image);
    else
        dbg(lvl_debug, "Try to draw image, but no painter");
}

/**
 * @brief	Drag layer.
 * @param	p	vector the bitmap is moved from base, or NULL to indicate 0:0 vector
 *
 * Move an overlay to a new position. The new position is used from the next time the overlay is drawn. This does
 * nothing for the root layer, which is dragged by QNavitQuick_2.
 */
void GraphicsQt::draw_drag(struct point *p) {
    if (m_parent) m_position = p ? QPoint(p->x, p->y) : QPoint();
}

void GraphicsQt::background_gc(NavitGraphicsContextInterface *gc) {
    //        dbg(lvl_debug,"register context %p on %p", gc, gr);
    m_background_gc = static_cast<GraphicsContextQt *>(gc);
    assert(m_background_gc);
}

/**
 * @brief Prepare the back buffer and start painting on it
 *
 * @param keep_content Start with the content that is currently on the screen instead of an empty image
 */
void GraphicsQt::begin_draw(bool keep_content) {
    if (m_size.isEmpty()) return;
    if (m_back.size() != m_size) m_back = QImage(m_size, QImage::Format_ARGB32_Premultiplied);

    /* m_front is only written by this thread, so it can be read without locking */
    if (keep_content && !m_front.isNull()) {
        if (m_front.size() == m_size) {
            /* reuses the memory of the back buffer, unlike an assignment */
            memcpy(m_back.bits(), m_front.constBits(), m_back.sizeInBytes());
        }
        else {
            m_back.fill(Qt::transparent);
            QPainter(&m_back).drawImage(0, 0, m_front);
        }
    }
    else {
        m_back.fill(Qt::transparent);
    }
    m_painter = std::make_unique<QPainter>(&m_back);
}

/**
 * @brief Finish painting and put the back buffer on the screen
 */
void GraphicsQt::end_draw() {
    m_painter.reset();
    {
        QMutexLocker locker(&m_root.m_frame_mutex);
        std::swap(m_front, m_back);
        m_front_position = m_position;
        if (m_background_gc) m_front_background = m_background_gc->brush().color();
    }

    NavitInstance &navitInstance = *m_root.m_navitInstance;
    if (m_parent) {
        emit navitInstance.overlayUpdated();
    }
    else {
        struct transformation *trans = navitInstance.getNavit().get_trans();
        emit navitInstance.mapUpdated(trans ? transform_get_scale(trans) : 0);
    }
}

void GraphicsQt::draw_mode(enum draw_mode_num mode) {
    switch (mode) {
        case draw_mode_begin:
        case draw_mode_begin_clear:
            m_elapsedTimer.restart();
            dbg(lvl_debug, "Begin drawing on context %p (use == %d)", this, m_use_count);
            m_use_count++;
            if (!m_painter)
                begin_draw(!m_parent && mode == draw_mode_begin);
            else
                dbg(lvl_debug, "drawing on %p already active", this);
            break;
        case draw_mode_end:
            dbg(lvl_debug, "End drawing on context %p (use == %d)", this, m_use_count);
            m_use_count--;
            if (m_use_count < 0) m_use_count = 0;
            if (m_use_count > 0) {
                dbg(lvl_debug, "drawing on %p still in use", this);
            }
            else if (m_painter) {
                end_draw();
            }
            else {
                dbg(lvl_debug, "Context %p not active!", this)
            }

            dbg(lvl_debug, "qt draw took : %lld milliseconds to complete", m_elapsedTimer.elapsed());
            break;
        default:
            dbg(lvl_debug, "Unknown drawing %d on context %p", mode, this);
            break;
    }
}

void GraphicsQt::resize_callback(int w, int h) {
    //        dbg(lvl_debug,"enter (%d, %d)", w, h);
    callback_list_call_attr_2(m_callbacks, attr_resize, GINT_TO_POINTER(w), GINT_TO_POINTER(h));
}

void *GraphicsQt::get_data(char const *type) {
    //        dbg(lvl_debug,"enter: %s", type);
    if (strcmp(type, "window") == 0) {
        struct window *win;
        //                dbg(lvl_debug,"window detected");
        win = g_new0(struct window, 1);
        win->priv = this;
        win->fullscreen = static_fullscreen;
        resize_callback(m_size.width(), m_size.height());
        return win;
    }
    if (strcmp(type, "engine") == 0) {
        // dbg(lvl_debug, "Hand over QQmlApplicationEngine");
        // return (m_engine);
        qWarning("Getting QQmlApplicationEngine is not implemented");
    }
    return NULL;
}

void GraphicsQt::image_free(struct graphics_image_priv *priv) {
    //        dbg(lvl_debug,"enter");
    delete priv;
}

/**
 * @brief	Calculate pixel space required for font display.
 * @param	gr	own private context
 * @param	font	font context to use (allocated by font_new)
 * @param	text	String to calculate bbox for
 * @param	dx	transformation matrix (16.16 fixpoint)
 * @param	dy	transformation matrix (16.16 fixpoint)
 * @param	ret	point array to fill. (low left, top left, top right, low right)
 * @param	estimate	???
 *
 * Calculates the bounding box around the given text.
 */
void GraphicsQt::get_text_bbox(
    struct graphics_font_priv *font, QString &text, int dx, int dy, struct point *ret, int estimate) {
    int i;
    struct point pt;
    QRect r;
    //        dbg(lvl_debug,"enter %s %d %d", text, dx, dy);

    /* use QFontMetrix for bbox calculation as we do not always have a painter */
    QFontMetrics fm(*font->font);
    r = fm.boundingRect(text);

    /* low left */
    ret[0].x = r.left();
    ret[0].y = r.bottom();
    /* top left */
    ret[1].x = r.left();
    ret[1].y = r.top();
    /* top right */
    ret[2].x = r.right();
    ret[2].y = r.top();
    /* low right */
    ret[3].x = r.right();
    ret[3].y = r.bottom();
    /* transform bbox if rotated */
    if (dy != 0 || dx != 0x10000) {
        for (i = 0; i < 4; i++) {
            pt = ret[i];
            ret[i].x = (pt.x * dx - pt.y * dy) / 0x10000;
            ret[i].y = (pt.y * dx + pt.x * dy) / 0x10000;
        }
    }
}

void GraphicsQt::overlay_disable(int disable) {
    {
        QMutexLocker locker(&m_root.m_frame_mutex);
        if (m_disable == !!disable) return;
        m_disable = disable;
    }
    emit m_root.m_navitInstance->overlayUpdated();
}

/**
 * @brief Change the size and position of an overlay. Takes effect the next time the overlay is drawn.
 */
void GraphicsQt::overlay_resize(struct point *p, int w, int h, int wraparound) {
    m_position = QPoint(p->x, p->y);
    resize(w, h);
}

/**
 * @brief Change the size of the picture. Takes effect the next time it is drawn.
 */
void GraphicsQt::resize(int w, int h) { m_size = QSize(w, h); }

#pragma region Unimplemented

int GraphicsQt::fullscreen(int on) {
    qWarning("Full screen setting is currently not implemented");
    // if (on)
    // {
    //     m_window->setWindowState(Qt::WindowFullScreen);
    // }
    // else
    // {
    //     m_window->setWindowState(Qt::WindowMaximized);
    // }
    return 1;
}

int GraphicsQt::static_fullscreen(struct window *w, int on) {
    if (w && w->priv) {
        auto this_ = static_cast<GraphicsQt *>(w->priv);
        return this_->fullscreen(on);
    }
    return 0;
}

/**
 * @brief Return number of dots per inch
 * @param gr self handle
 * @return dpi value
 */
navit_float GraphicsQt::get_dpi() {
    qreal dpi = 96;
    //    QScreen* primary = navit_app->primaryScreen();
    //    if (primary != nullptr) {
    //        dpi = primary->physicalDotsPerInch();
    //    }
    return (navit_float)dpi;
}

void GraphicsQt::draw_image_warp(
    NavitGraphicsContextInterface *fg, struct point *p, int count, struct graphics_image_priv *img) {}

int GraphicsQt::set_attr(struct attr *attr) { return 1; }

int GraphicsQt::show_native_keyboard(struct graphics_keyboard *kbd) { return 1; }

void GraphicsQt::hide_native_keyboard(struct graphics_keyboard *kbd) {}

#pragma region end
#pragma region GraphicsContext

GraphicsContextQt::GraphicsContextQt() : m_brush(Qt::SolidPattern) {}

GraphicsContextQt::~GraphicsContextQt() {}

QPen &GraphicsContextQt::pen() { return m_pen; }

QBrush &GraphicsContextQt::brush() { return m_brush; }

QPen &GraphicsContextQt::bg_pen() { return m_bg_pen; }

QBrush &GraphicsContextQt::bg_brush() { return m_bg_brush; }

void GraphicsContextQt::set_linewidth(int w) {
    //        dbg(lvl_debug,"enter gc=%p, %d", gc, w);
    m_pen.setWidth(w);
}

void GraphicsContextQt::set_dashes(int w, int offset, unsigned char *dash_list, int n) {
    if (n <= 0) {
        dbg(lvl_error, "Refuse to set dashes without dash pattern");
    }
    /* use Qt dash feature */
    QVector<qreal> dashes;
    m_pen.setWidth(w);
    m_pen.setDashOffset(offset);
    for (int a = 0; a < n; a++) {
        dashes << dash_list[a];
    }
    /* Qt requires the pattern to have even element count. Add the last
     * element twice if n doesn't divide by two
     */
    if ((n % 2) != 0) {
        dashes << dash_list[n - 1];
    }
    m_pen.setDashPattern(dashes);
}

void GraphicsContextQt::set_foreground(const QColor &c) {
    m_pen.setColor(c);
    m_brush.setColor(c);
}

void GraphicsContextQt::set_background(const QColor &c) {
    m_bg_pen.setColor(c);
    m_bg_brush.setColor(c);
}

void GraphicsContextQt::set_texture(struct graphics_image *img) {
    if (!img) {
        // disable texture mode
        m_brush.setStyle(Qt::SolidPattern);
    }
    else {
        // set and enable texture
        const QImage &image = img->priv->image;
        QImage background(image.size(), QImage::Format_ARGB32_Premultiplied);
        // Use fill color
        background.fill(m_brush.color());
        // Blit the (transparent) image on it.
        QPainter(&background).drawImage(0, 0, image);
        // Set the texture to the brush.
        m_brush.setTextureImage(background);
    }
}

#pragma endregion
#pragma region Fonts

void GraphicsQt::font_destroy(struct graphics_font_priv *font) {
    //        dbg(lvl_debug,"enter");
    if (font->font != nullptr) delete (font->font);
    g_free(font);
}

/**
 * List of font families to use, in order of preference
 */
static const char *fontfamilies[] = {
    "Liberation Sans", "Arial", "NcrBI4nh", "luximbi", "FreeSans", "DejaVu Sans", NULL,
};

/**
 * @brief	Allocate a font context
 * @param	gr	own private context
 * @param	meth	fill this structure with correct functions to be called with handle as interface to font
 * @param	font	font family e.g. "Arial"
 * @param	size	Font size in 16.6 fractional points @ 300dpi. This is bullsh***. The encoding is freetypes
 *          16.6 fixed point format usually giving points. One point is usually 72th part of an inch. But
 *          navit does not honor dpi correct. It's traditionally used freetype backend is fixed to 300 dpi.
 *          So this value is (300/72) pixels
 * @param	flags	Font flags (currently 1 if bold and 0 if not)
 *
 * @return	font handle
 *
 * Allocates a font handle and returnes filled interface stucture
 */

graphics_font_priv *GraphicsQt::font_new(char *font, int size, int flags) {
    int a = 0;
    struct graphics_font_priv *font_priv;
    dbg(lvl_debug, "enter (font %s, %d, 0x%x)", font, size, flags);
    font_priv = g_new0(struct graphics_font_priv, 1);
    font_priv->font = new QFont(fontfamilies[0]);
    if (font != nullptr) font_priv->font->setFamily(font);
    /* search for exact font match */
    while ((!font_priv->font->exactMatch()) && (fontfamilies[a] != nullptr)) {
        font_priv->font->setFamily(fontfamilies[a]);
        a++;
    }
    if (font_priv->font->exactMatch()) {
        dbg(lvl_debug, "Exactly matching font: %s", font_priv->font->family().toUtf8().data());
    }
    else {
        /* set any font*/
        if (font != nullptr) {
            font_priv->font->setFamily(font);
        }
        else {
            font_priv->font->setFamily(fontfamilies[0]);
        }
        dbg(lvl_debug, "No matching font. Resort to: %s", font_priv->font->family().toUtf8().data());
    }

    /* Convert silly font size to pixels. by 64 is to convert fixpoint to int. */
    // TODO : Fix below calculation
    font_priv->font->setPixelSize(((size * 400) / 72) / 64);
    // font_priv->font->setStyleStrategy(QFont::PreferAntialias);
    // font_priv->font->setStyleStrategy(QFont::NoSubpixelAntialias);
    /* Check for bold font */
    if (flags) {
        font_priv->font->setBold(true);
    }

    return font_priv;
}
#pragma endregion
#pragma region "Register plugin"

NavitGraphicsInterface *new_qt_graphics(NavitInterface &navit, callback_list *cbl) {
    return new GraphicsQt(navit, cbl);
}

NavitGraphicsInterface *new_qt_graphics_overlay(point p, int w, int h, int wraparound, NavitGraphicsInterface &parent) {
    return new GraphicsQt(p, w, h, wraparound, parent);
}

NavitGraphicsContextInterface *new_qt_graphics_context() { return new GraphicsContextQt(); }

GraphicsFunctions *get_graphics_functions() {
    return new GraphicsFunctions{
        new_qt_graphics,
        new_qt_graphics_overlay,
        new_qt_graphics_context,
    };
}

static void init_graphics_qt_resources() { Q_INIT_RESOURCE(graphics_qt); }

extern "C" G_MODULE_EXPORT void plugin_init() {
    qDebug() << "Graphics plugin init";
    init_graphics_qt_resources();
    dbg(lvl_debug, "Graphics plugin init");

    /* register our QtQuick widget to allow it's usage within QML */
    qmlRegisterType<QNavitQuick_2>("Navit.Graphics", 2, 0, "NavitMap");
    qmlRegisterType<NavitPOIModel>("Navit.POI", 1, 0, "NavitPOIModel");
    qmlRegisterType<NavitRecentsModel>("Navit.Recents", 1, 0, "NavitRecentsModel");
    qmlRegisterType<NavitFavouritesModel>("Navit.Favourites", 1, 0, "NavitFavouritesModel");
    qmlRegisterType<NavitSearchModel>("Navit.Search", 1, 0, "NavitSearchModel");
    qmlRegisterType<NavitRoute>("Navit.Route", 1, 0, "NavitRoute");
    qmlRegisterType<NavitLayoutsModel>("Navit.Layouts", 1, 0, "NavitLayouts");
    qmlRegisterType<NavitLayersModel>("Navit.Layers", 1, 0, "NavitLayers");
    qmlRegisterType<NavitVehiclesModel>("Navit.Vehicles", 1, 0, "NavitVehicles");
    qmlRegisterType<NavitMapsModel>("Navit.Maps", 1, 0, "NavitMaps");

    plugin_register_category(plugin_category_graphics, "qt", (void *)get_graphics_functions);
    qt_event_init();
}

#pragma endregion