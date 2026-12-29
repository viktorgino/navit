/**
 * Navit, a modular navigation system.
 * Copyright (C) 2005-2019 Navit Team
 * Copyright (C) 2019 Viktor Verebelyi <me@viktorgino.me>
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

#include "core/item_type.h"
#include "navit.h"

#include "point.h" /* needs to be before graphics.h */

#include "graphics.h"

#include "QNavitQuick_2.h"
#include "graphics_qt.h"
#include "core/core_thread.h"
#include <QPainter>
#include <utility>

QNavitQuick_2::QNavitQuick_2(QQuickItem *parent) : QQuickPaintedItem(parent) {}

QNavitQuick_2::~QNavitQuick_2() = default;

/** @brief Change something on the core thread, does nothing if there is no Navit */
void QNavitQuick_2::postToNavit(std::function<void(NavitInterface &navit)> task) {
    if (!m_navit) return;
    CoreThread::post([navit = m_navit, task = std::move(task)] {
        if (navit) task(navit->getNavit());
    });
}

void QNavitQuick_2::paint(QPainter *painter) {
    if (!m_graphics) return;

    const GraphicsFrame frame = m_graphics->frame();
    /* color background if any */
    if (frame.background.isValid()) painter->fillRect(boundingRect(), frame.background);

    painter->save();
    painter->setTransform(m_gesture, true);
    /* a map that is only moved stays sharp */
    painter->setRenderHint(QPainter::SmoothPixmapTransform, m_gesture.type() > QTransform::TxTranslate);
    painter->drawImage(0, 0, frame.map);
    painter->restore();
    /* the vehicle keeps its size */
    for (const GraphicsFrame::Overlay &overlay : frame.overlays) {
        const QPointF center = QRectF(overlay.position, overlay.image.size()).center();
        painter->drawImage(overlay.position + (m_gesture.map(center) - center).toPoint(), overlay.image);
    }
}

void QNavitQuick_2::geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry) {
    QQuickPaintedItem::geometryChange(newGeometry, oldGeometry);
    if (newGeometry.size() != oldGeometry.size()) requestResize();
}

/**
 * @brief Tell Navit about the size of the map. The core thread changes the buffers, and draws the map again.
 */
void QNavitQuick_2::requestResize() {
    const QSize size = QSizeF(width(), height()).toSize();
    if (size.isEmpty()) return;
    postToNavit([graphics = m_graphics, size](NavitInterface &) {
        if (graphics) graphics->resize(size.width(), size.height());
    });
    showRoute();
}

void QNavitQuick_2::previewGesture(QPointF from, QPointF to, double zoom, double rotation) {
    m_overview = false;
    m_gesture =
        QTransform::fromTranslate(to.x(), to.y()).rotate(rotation).scale(zoom, zoom).translate(-from.x(), -from.y());
    tellCenter();
    update();
    emit viewChanged();
}

void QNavitQuick_2::applyGesture(QPointF from, QPointF to, double zoom, double rotation) {
    m_overview = false;
    if (zoom != 1) pauseAutoZoom();
    const QPoint start = from.toPoint(), end = to.toPoint();
    postToNavit([=, degrees = qRound(rotation)](NavitInterface &navit) {
        navit.transformView({start.x(), start.y()}, {end.x(), end.y()}, zoom, degrees);
    });
    /* a parked vehicle doesn't send its position, and wouldn't be at its place any more */
    if (m_followVehicle) centerOnPosition();
}

/** Everything about places of the map belongs to this picture from now on */
void QNavitQuick_2::useLastPicture() {
    m_gesture.reset();
    m_view = m_graphics ? m_graphics->frame().view : std::nullopt;
    tellCenter();
    update();
}

/** What is searched is close to this place, also if the user has just moved it there and it isn't drawn again yet */
void QNavitQuick_2::tellCenter() {
    if (!m_navit || !m_view) return;
    const QPoint center = coordinateAt(m_view->width() / 2, m_view->height() / 2);
    m_navit->setMapCenter({{center.x(), center.y()}, m_view->pro()});
    m_navit->setMapMoved(!m_followVehicle && !m_overview);
}

void QNavitQuick_2::onMapUpdated(qlonglong scale) {
    useLastPicture();
    emit viewChanged();

    int bits = 0;
    while (scale >> bits) bits++;
    const int zoomLevel = 19 - bits;
    if (m_zoomLevel != zoomLevel) {
        m_zoomLevel = zoomLevel;
        emit zoomLevelChanged();
    }
}
void QNavitQuick_2::mapMove(int originX, int originY, int destinationX, int destinationY) {
    m_overview = false;
    postToNavit([=](NavitInterface &navit) {
        struct point origin = {originX, originY}, destination = {destinationX, destinationY};
        navit.drag_map(&origin, &destination);
    });
}

/** The user zooms while the vehicle is followed, the automatic zoom would undo that. See returnToVehicle(). */
void QNavitQuick_2::pauseAutoZoom() {
    m_overview = false;
    if (!m_followVehicle || !m_autoZoom || m_autoZoomPaused) return;
    m_autoZoomPaused = true;
    m_pausedScale = readScale();
    postToNavit([](NavitInterface &navit) { navit.setAutozoomActive(false); });
    emit propertiesChanged();
}

void QNavitQuick_2::resumeAutoZoom() {
    if (m_autoZoomPaused) setAutozoom(true);
}

void QNavitQuick_2::zoomIn(int zoomLevel) {
    pauseAutoZoom();
    postToNavit([=](NavitInterface &navit) { navit.zoom_in(zoomLevel, nullptr); });
}

void QNavitQuick_2::zoomOut(int zoomLevel) {
    pauseAutoZoom();
    postToNavit([=](NavitInterface &navit) { navit.zoom_out(zoomLevel, nullptr); });
}

void QNavitQuick_2::zoomInToPoint(int zoomLevel, int x, int y) {
    pauseAutoZoom();
    postToNavit([zoomLevel, p = point{x, y}](NavitInterface &navit) mutable { navit.zoom_in(zoomLevel, &p); });
}

void QNavitQuick_2::zoomOutFromPoint(int zoomLevel, int x, int y) {
    pauseAutoZoom();
    postToNavit([zoomLevel, p = point{x, y}](NavitInterface &navit) mutable { navit.zoom_out(zoomLevel, &p); });
}

void QNavitQuick_2::zoomToRoute() {
    setFollowVehicle(false);
    sendPitch(0);
    m_overview = true;
    showRoute();
}

/** Only while the overview is there: something else has to fit into the view */
void QNavitQuick_2::showRoute() {
    if (!m_overview) return;
    postToNavit([area = m_freeArea.toRect()](NavitInterface &navit) { navit.zoom_to_route(area); });
}

void QNavitQuick_2::setFreeArea(const QRectF &area) {
    if (m_freeArea == area) return;
    m_freeArea = area;
    emit propertiesChanged();
    showRoute();
}

void QNavitQuick_2::setShowOtherRoutes(bool show) {
    if (m_showOtherRoutes == show) return;
    m_showOtherRoutes = show;
    postToNavit([show](NavitInterface &navit) { navit.setShowOtherRoutes(show); });
    emit propertiesChanged();
    showRoute();
}

void QNavitQuick_2::setPitch(int pitch) {
    if (m_settings) m_settings->pitch = pitch;
    sendPitch(pitch);
}

void QNavitQuick_2::sendPitch(int pitch) {
    if (m_navit) {
        postToNavit([pitch](NavitInterface &navit) { navit.setPitch(pitch); });
        /* the core turns the map around another place, see setFollowVehicle() */
        if (m_followVehicle) centerOnPosition();
        m_pitch = pitch;
        emit propertiesChanged();
    }
}

void QNavitQuick_2::setFollowVehicle(bool followVehicle) {
    if (!m_navit) return;
    if (followVehicle) m_overview = false;
    if (m_followVehicle != followVehicle) {
        m_followVehicle = followVehicle;
        m_navit->setMapMoved(!followVehicle && !m_overview);
        if (!followVehicle)
            saveSettings();
        else
            restoreSettings();
        emit propertiesChanged();
    }
    /* This is the last one, the automatic zoom would wait after the scale was changed otherwise. It is always sent: the
     * core can be busy, and it is read again before that. */
    postToNavit([=](NavitInterface &navit) { navit.setFollowVehicle(followVehicle); });
    /* the core only moves the map with the next position, and a parked vehicle doesn't send one */
    if (followVehicle) centerOnPosition();
}

void QNavitQuick_2::saveSettings() {
    /* it was read when the pause began, and the automatic zoom isn't there to find it again */
    const std::shared_ptr<long> scale = m_autoZoomPaused ? m_pausedScale : readScale();
    m_settings = {.orientation = readOrientation(), .pitch = m_pitch, .scale = scale};
}

void QNavitQuick_2::restoreSettings() {
    const std::optional<Settings> settings = std::exchange(m_settings, std::nullopt);
    if (!settings) return;
    postToNavit([value = settings->orientation](NavitInterface &navit) { navit.setOrientation(*value); });
    if (settings->pitch != m_pitch) sendPitch(settings->pitch);
    sendScale(settings->scale);
    resumeAutoZoom();
}

/** The core knows it earlier than the last picture, and may still have to zoom */
std::shared_ptr<long> QNavitQuick_2::readScale() {
    auto ret = std::make_shared<long>(1);
    postToNavit([ret](NavitInterface &navit) { *ret = navit.get_trans()->scale(); });
    return ret;
}

/** The same for the direction, `m_orientation` is the old one until the core has told the new one */
std::shared_ptr<int> QNavitQuick_2::readOrientation() {
    auto ret = std::make_shared<int>(-1);
    postToNavit([ret](NavitInterface &navit) { *ret = navit.getOrientation(); });
    return ret;
}

void QNavitQuick_2::sendScale(const std::shared_ptr<long> &scale) {
    postToNavit([scale](NavitInterface &navit) {
        const Point2i center{navit.get_width() / 2, navit.get_height() / 2};
        navit.transformView(center, center, static_cast<double>(navit.get_trans()->scale()) / *scale, 0);
    });
}

void QNavitQuick_2::returnToVehicle() {
    setFollowVehicle(true);
    resumeAutoZoom();
    centerOnPosition();
}

void QNavitQuick_2::turnByHand(int orientation, int pitch) {
    setFollowVehicle(false);
    m_overview = false;
    sendOrientation(orientation);
    sendPitch(pitch);
}

void QNavitQuick_2::setTracking(bool tracking) {
    postToNavit([=](NavitInterface &navit) { navit.setTracking(tracking); });
}

void QNavitQuick_2::setAutozoom(bool autoZoom) {
    if (!m_navit) return;
    /* the user wants to keep the one that is shown now */
    if (m_settings && !autoZoom) m_settings->scale = readScale();
    /* the automatic zoom doesn't care about small differences */
    if (m_autoZoomPaused && autoZoom && m_followVehicle) sendScale(m_pausedScale);
    m_autoZoomPaused = false;
    m_autoZoom = autoZoom;
    postToNavit([=](NavitInterface &navit) { navit.setAutozoomActive(autoZoom); });
    emit propertiesChanged();
}

void QNavitQuick_2::setOrientation(int orientation) {
    if (m_settings) m_settings->orientation = std::make_shared<int>(orientation);
    sendOrientation(orientation);
}

void QNavitQuick_2::sendOrientation(int orientation) {
    postToNavit([=](NavitInterface &navit) { navit.setOrientation(orientation); });
    if (m_followVehicle) centerOnPosition();
}

NavitController *QNavitQuick_2::navitController() { return m_navit; }

void QNavitQuick_2::setNavitController(NavitController *navit) {
    if (m_navit == navit) return;
    if (m_navit) {
        disconnect(m_navit, nullptr, this, nullptr);
        disconnect(&m_navit->getNavit().getSignals(), nullptr, this, nullptr);
    }

    m_navit = navit;
    m_graphics = navit ? static_cast<GraphicsQt *>(&navit->getGraphics()) : nullptr;
    if (m_navit) {
        NavitInterface &navit_interface = m_navit->getNavit();

        /* both are emitted from the core thread */
        connect(navit, &NavitController::mapUpdated, this, &QNavitQuick_2::onMapUpdated, Qt::QueuedConnection);
        connect(navit, &NavitController::overlayUpdated, this, [this] { update(); }, Qt::QueuedConnection);

        const NavitSignals *signal = &navit_interface.getSignals();
        connect(signal, &NavitSignals::destinationChanged, this, &QNavitQuick_2::showRoute);
        connect(signal, &NavitSignals::routesChanged, this, &QNavitQuick_2::showRoute);
        connect(signal, &NavitSignals::orientationChanged, this, [this](int degrees) {
            m_orientation = degrees;
            emit propertiesChanged();
        });
        connect(signal, &NavitSignals::followCursorChanged, this, [this](bool enabled) {
            m_followVehicle = enabled;
            m_navit->setMapMoved(!enabled && !m_overview);
            emit propertiesChanged();
        });
        connect(signal, &NavitSignals::trackingChanged, this, [this](bool enabled) {
            m_tracking = enabled;
            emit propertiesChanged();
        });
        connect(signal, &NavitSignals::autozoomChanged, this, [this](bool enabled) {
            if (!m_autoZoomPaused) m_autoZoom = enabled;
            emit propertiesChanged();
        });

        m_orientation = navit_interface.getOrientation();
        m_followVehicle = navit_interface.isFollowingVehicle();
        m_tracking = navit_interface.isTracking();
        m_autoZoom = navit_interface.isAutozoomActive();
        m_pitch = navit_interface.getPitch();
        m_autoZoomPaused = false;
        m_settings.reset();
        if (!m_followVehicle) saveSettings();
        m_overview = false;
        navit_interface.setShowOtherRoutes(m_showOtherRoutes);

        navit_interface.setAutozoom(1, 0, 30);

        requestResize();
        emit propertiesChanged();
    }
    useLastPicture();
    emit navitChanged();
}

QPoint QNavitQuick_2::coordinateAt(int x, int y) const {
    if (!m_view) return {};
    const QPoint position = m_gesture.inverted().map(QPointF(x, y)).toPoint();
    /* use the center if there is only sky at this place */
    const Point2i c = m_view->toMap({position.x(), position.y()}).value_or(m_view->center());
    return {c.x, c.y};
}

void QNavitQuick_2::showAt(QPoint coordinate, QPointF position) {
    m_overview = false;
    setFollowVehicle(false);
    postToNavit([coordinate, to = position.toPoint()](NavitInterface &navit) {
        const Transform &view = *navit.get_trans();
        struct pcoord center = {view.pro(), coordinate.x(), coordinate.y()};
        navit.set_center(&center, 1);
        if (const std::optional<Point2i> from = view.toScreen(center.pro, {center.x, center.y}))
            navit.transformView(*from, {to.x(), to.y()}, 1, 0);
    });
}

QVariant QNavitQuick_2::positionOf(QPoint coordinate) const {
    if (!m_view) return {};
    const std::optional<Point2i> position = m_view->toScreen(m_view->pro(), {coordinate.x(), coordinate.y()});
    return position ? m_gesture.map(QPointF(position->x, position->y)) : QVariant();
}

void QNavitQuick_2::centerOnPosition() {
    postToNavit([](NavitInterface &navit) { navit.set_center_cursor_draw(); });
}
