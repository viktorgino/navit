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
#include "core/logging.h"
// #include <QDBusConnection>
// #include <QDBusInterface>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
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

#ifdef HAVE_QUICK3D
#include "renderer3d/label_overlay_controller.h"
#include "renderer3d/map_camera_controller.h"
#include "renderer3d/map_tile_manager.h"
#include "renderer3d/route_geometry.h"
#include "renderer3d/vehicle_marker_geometry.h"
#endif

GraphicsQt::GraphicsQt(NavitInterface &navit, callback_list *cbl, QObject *parent)
    : QObject(parent), m_parent(nullptr), m_root(*this), m_callbacks(cbl), m_size(200, 200) {
    qCDebug(lcGraphics) << "graphics_qt_new";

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
    qCDebug(lcGraphics) << "graphics_qt_new::overlay";
    m_parent->overlay_add(*this);
}

GraphicsQt::~GraphicsQt() {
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

/**
 * @brief Render or load an image file
 *
 * @param size Size to render vector images with, invalid to use the default size of the image
 */
static QImage load_image(const QString &path, QSize size) {
    if (path.endsWith(".svg") || path.endsWith(".svgz")) {
        QSvgRenderer renderer(path);
        if (renderer.isValid()) {
            /* assume "standard" size if size is not given */
            if (size.width() <= 0) size.setWidth(renderer.defaultSize().width());
            if (size.height() <= 0) size.setHeight(renderer.defaultSize().height());
            QImage image(size, QImage::Format_ARGB32_Premultiplied);
            image.fill(Qt::transparent);
            QPainter painter(&image);
            renderer.render(&painter);
            return image;
        }
    }
    return QImage(path).convertToFormat(QImage::Format_ARGB32_Premultiplied);
}

std::unique_ptr<NavitGraphicsImageInterface> GraphicsQt::image_new(
    const QString &path, int *w, int *h, struct point *hot, int rotation) {
    if (path.isEmpty()) {
        dbg(lvl_debug, "Refuse to load image without path");
        return nullptr;
    }
    QString file = path;
    if (!QFile::exists(file)) {
        /* Either navit wants us to guess file name by ommitting the extension, or the file does really not exist. */
        if (!QFileInfo(file).suffix().isEmpty()) return nullptr;
        file += ".svg";
        if (!QFile::exists(file)) return nullptr;
    }

    const QSize size(*w, *h);
    QImage image = load_image(file, size);
    if (image.isNull()) {
        dbg(lvl_warning, "can't load image %s", file.toLocal8Bit().data());
        return nullptr;
    }
    if (!size.isEmpty() && image.size() != size) image = image.scaled(size);

    *w = image.width();
    *h = image.height();
    if (hot) {
        hot->x = *w / 2;
        hot->y = *h / 2;
    }
    return std::make_unique<GraphicsImageQt>(image);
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
    NavitGraphicsContextInterface *fg, NavitGraphicsContextInterface *bg, const NavitGraphicsFontInterface *font,
    QString &text, struct point *p, int dx, int dy) {
    if (!m_painter || !font) return;

    const QTransform saved = m_painter->worldTransform();
    const qreal cos = dx / 65536.0;
    const qreal sin = dy / 65536.0;
    m_painter->setWorldTransform(QTransform(cos, sin, -sin, cos, p->x, p->y), true);

    QPainterPath path;
    path.addText(0, 0, static_cast<const GraphicsFontQt *>(font)->font(), text);
    if (bg) {
        const QColor color = static_cast<GraphicsContextQt *>(bg)->pen().color();
        m_painter->strokePath(path, QPen(color, 3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    }
    m_painter->fillPath(path, static_cast<GraphicsContextQt *>(fg)->pen().color());

    m_painter->setWorldTransform(saved);
}

void GraphicsQt::draw_image(
    NavitGraphicsContextInterface *fg, struct point *p, const NavitGraphicsImageInterface *img) {
    //        dbg(lvl_debug,"enter");
    if (m_painter != nullptr)
        m_painter->drawImage(p->x, p->y, static_cast<const GraphicsImageQt *>(img)->image());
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
        emit navitInstance.mapUpdated(trans ? trans->scale() : 0);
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
                dbg(lvl_debug, "Context %p not active!", this);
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
        qCWarning(lcGraphics, "Getting QQmlApplicationEngine is not implemented");
    }
    return NULL;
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
    const NavitGraphicsFontInterface *font, QString &text, int dx, int dy, struct point *ret, int estimate) {
    int i;
    struct point pt;
    QRect r;
    //        dbg(lvl_debug,"enter %s %d %d", text, dx, dy);

    /* use QFontMetrix for bbox calculation as we do not always have a painter */
    QFontMetrics fm(static_cast<const GraphicsFontQt *>(font)->font());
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
    qCWarning(lcGraphics, "Full screen setting is currently not implemented");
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
    NavitGraphicsContextInterface *fg, struct point *p, int count, const NavitGraphicsImageInterface *img) {}

int GraphicsQt::set_attr(struct attr *attr) { return 1; }

int GraphicsQt::show_native_keyboard(struct graphics_keyboard *kbd) { return 1; }

void GraphicsQt::hide_native_keyboard(struct graphics_keyboard *kbd) {}

#pragma region end
#pragma region GraphicsContext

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

/* There is nothing that is drawn with the background colour, text gets its outline from a separate context */
void GraphicsContextQt::set_background(const QColor &c) {}

void GraphicsContextQt::set_texture(const NavitGraphicsImageInterface *img) {
    if (!img) {
        // disable texture mode
        m_brush = QBrush(m_brush.color());
        return;
    }
    const QImage &image = static_cast<const GraphicsImageQt *>(img)->image();
    QImage background(image.size(), QImage::Format_ARGB32_Premultiplied);
    // Use fill color
    background.fill(m_brush.color());
    // Blit the (transparent) image on it.
    QPainter(&background).drawImage(0, 0, image);
    // Set the texture to the brush.
    m_brush.setTextureImage(background);
}

#pragma endregion
#pragma region Fonts

/**
 * List of font families to use if the one of the layout isn't available, in order of preference
 */
static const QStringList font_families = {
    "Liberation Sans", "Arial", "Noto Sans", "DejaVu Sans", "FreeSans", "NcrBI4nh", "luximbi",
};

/**
 * @brief	Allocate a font context
 * @param	family	font family e.g. "Arial"
 * @param	size	Font size in 16.6 fractional points @ 300dpi. This is bullsh***. The encoding is freetypes
 *          16.6 fixed point format usually giving points. One point is usually 72th part of an inch. But
 *          navit does not honor dpi correct. It's traditionally used freetype backend is fixed to 300 dpi.
 *          So this value is (300/72) pixels
 * @param	flags	Font flags (currently 1 if bold and 0 if not)
 *
 * @return	font handle
 *
 * Falls back to one of font_families, and to the default font of Qt if there is none of them.
 */
std::unique_ptr<NavitGraphicsFontInterface> GraphicsQt::font_new(const QString &family, int size, int flags) {
    static const bool have_fonts = [] {
        const bool ret = !QFontDatabase::families().isEmpty();
        if (!ret) qCWarning(lcGraphics) << "No fonts found, labels won't be readable. Install one of" << font_families;
        return ret;
    }();
    Q_UNUSED(have_fonts);

    QStringList families = font_families;
    if (!family.isEmpty()) families.prepend(family);
    QFont font(families);
    /* Convert silly font size to pixels. by 64 is to convert fixpoint to int. */
    // TODO : Fix below calculation
    font.setPixelSize(std::max(((size * 400) / 72) / 64, 1));
    font.setBold(flags);
    return std::make_unique<GraphicsFontQt>(font);
}
#pragma endregion
#pragma region "Register plugin"

static std::unique_ptr<NavitGraphicsInterface> new_qt_graphics(NavitInterface &navit, callback_list *cbl) {
    return std::make_unique<GraphicsQt>(navit, cbl);
}

static std::unique_ptr<NavitGraphicsInterface> new_qt_graphics_overlay(
    point p, int w, int h, int wraparound, NavitGraphicsInterface &parent) {
    return std::make_unique<GraphicsQt>(p, w, h, wraparound, parent);
}

static std::unique_ptr<NavitGraphicsContextInterface> new_qt_graphics_context() {
    return std::make_unique<GraphicsContextQt>();
}

static GraphicsFunctions *get_graphics_functions() {
    static GraphicsFunctions functions = {new_qt_graphics, new_qt_graphics_overlay, new_qt_graphics_context};
    return &functions;
}

static void init_graphics_qt_resources() { Q_INIT_RESOURCE(graphics_qt); }

extern "C" G_MODULE_EXPORT void plugin_init() {
    qCDebug(lcGraphics) << "Graphics plugin init";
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
#ifdef HAVE_QUICK3D
    qmlRegisterType<MapCameraController>("Navit.Map3D", 1, 0, "MapCameraController");
    qmlRegisterType<MapTileManager>("Navit.Map3D", 1, 0, "MapTileManager");
    qmlRegisterType<LabelOverlayController>("Navit.Map3D", 1, 0, "LabelOverlayController");
    qmlRegisterType<RouteGeometry>("Navit.Map3D", 1, 0, "RouteGeometry");
    qmlRegisterType<VehicleMarkerGeometry>("Navit.Map3D", 1, 0, "VehicleMarkerGeometry");
#endif

    plugin_register_category(plugin_category_graphics, "qt", (void *)get_graphics_functions);
    qt_event_init();
}

#pragma endregion