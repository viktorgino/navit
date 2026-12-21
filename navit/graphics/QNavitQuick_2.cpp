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

#ifdef HAVE_UNISTD_H
#include <unistd.h>
#endif

#include "config.h"
#include "item.h" /* needs to be first, as attr.h depends on it */
#include "navit.h"

#include "debug.h"

#include "point.h" /* needs to be before graphics.h */

#include "graphics.h"
#include "keys.h"
#include "window.h"

#if defined(WINDOWS) || defined(WIN32) || defined(HAVE_API_WIN32_CE)
#include <windows.h>
#endif
#include "QNavitQuick_2.h"
#include "graphics_qt.h"
#include "core/core_thread.h"
#include <QPainter>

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
}

void QNavitQuick_2::previewGesture(QPointF from, QPointF to, double zoom, double rotation) {
    m_gesture =
        QTransform::fromTranslate(to.x(), to.y()).rotate(rotation).scale(zoom, zoom).translate(-from.x(), -from.y());
    update();
}

void QNavitQuick_2::applyGesture(QPointF from, QPointF to, double zoom, double rotation) {
    const QPoint start = from.toPoint(), end = to.toPoint();
    postToNavit([=, degrees = qRound(rotation)](NavitInterface &navit) {
        navit.transformView({start.x(), start.y()}, {end.x(), end.y()}, zoom, degrees);
    });
}

void QNavitQuick_2::onMapUpdated(qlonglong scale) {
    m_gesture.reset();
    update();

    int bits = 0;
    while (scale >> bits) bits++;
    const int zoomLevel = 19 - bits;
    if (m_zoomLevel != zoomLevel) {
        m_zoomLevel = zoomLevel;
        emit zoomLevelChanged();
    }
}
void QNavitQuick_2::mapMove(int originX, int originY, int destinationX, int destinationY) {
    postToNavit([=](NavitInterface &navit) {
        struct point origin = {originX, originY}, destination = {destinationX, destinationY};
        navit.drag_map(&origin, &destination);
    });
}

void QNavitQuick_2::zoomIn(int zoomLevel) {
    postToNavit([=](NavitInterface &navit) { navit.zoom_in(zoomLevel, nullptr); });
}

void QNavitQuick_2::zoomOut(int zoomLevel) {
    postToNavit([=](NavitInterface &navit) { navit.zoom_out(zoomLevel, nullptr); });
}

void QNavitQuick_2::zoomInToPoint(int zoomLevel, int x, int y) {
    postToNavit([zoomLevel, p = point{x, y}](NavitInterface &navit) mutable { navit.zoom_in(zoomLevel, &p); });
}

void QNavitQuick_2::zoomOutFromPoint(int zoomLevel, int x, int y) {
    postToNavit([zoomLevel, p = point{x, y}](NavitInterface &navit) mutable { navit.zoom_out(zoomLevel, &p); });
}

void QNavitQuick_2::zoomToRoute() {
    postToNavit([](NavitInterface &navit) { navit.zoom_to_route(1); });
}

void QNavitQuick_2::setNavitNumProperty(enum attr_type type, int value) {
    postToNavit([type, value](NavitInterface &navit) {
        struct attr attr;
        attr.type = type;
        attr.u.num = value;
        navit.set_attr(&attr);
    });
}

int QNavitQuick_2::getNavitNumProperty(enum attr_type type) {
    struct attr attr{};
    if (m_navit) {
        m_navit->getNavit().get_attr(type, &attr, nullptr);
    }
    return attr.u.num;
}

void QNavitQuick_2::setPitch(int pitch) {
    if (m_navit) {
        postToNavit([pitch](NavitInterface &navit) { navit.setPitch(pitch); });
        m_pitch = pitch;
        emit propertiesChanged();
    }
}

void QNavitQuick_2::setFollowVehicle(bool followVehicle) {
    setNavitNumProperty(attr_follow, followVehicle);
    setNavitNumProperty(attr_follow_cursor, followVehicle);
}

void QNavitQuick_2::setTracking(bool tracking) { setNavitNumProperty(attr_tracking, tracking); }

void QNavitQuick_2::setAutozoom(bool autoZoom) { setNavitNumProperty(attr_autozoom_active, (int)autoZoom); }

void QNavitQuick_2::setOrientation(int orientation) { setNavitNumProperty(attr_orientation, orientation); }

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
        connect(signal, &NavitSignals::orientationChanged, this, [this](int degrees) {
            m_orientation = degrees;
            emit propertiesChanged();
        });
        connect(signal, &NavitSignals::followCursorChanged, this, [this](bool enabled) {
            m_followVehicle = enabled;
            emit propertiesChanged();
        });
        connect(signal, &NavitSignals::trackingChanged, this, [this](bool enabled) {
            m_tracking = enabled;
            emit propertiesChanged();
        });
        connect(signal, &NavitSignals::autozoomChanged, this, [this](bool enabled) {
            m_autoZoom = enabled;
            emit propertiesChanged();
        });

        m_orientation = getNavitNumProperty(attr_orientation);
        m_followVehicle = getNavitNumProperty(attr_follow_cursor);
        m_tracking = getNavitNumProperty(attr_tracking);
        m_autoZoom = getNavitNumProperty(attr_autozoom_active);
        m_pitch = navit_interface.getPitch();

        navit_interface.setAutozoom(1, 0, 30);

        setNavitNumProperty(attr_timeout, 1);  // Set auto zoom minimum distance
        requestResize();
        update();
        emit propertiesChanged();
    }
    emit navitChanged();
}

QPoint QNavitQuick_2::coordinateAt(int x, int y) {
    if (!m_navit) return {};
    const coord c = NavitHelper::positionToCoord(m_navit->getNavit(), x, y);
    return {c.x, c.y};
}

void QNavitQuick_2::centerOn(QPoint coordinate) {
    setFollowVehicle(false);
    postToNavit([coordinate](NavitInterface &navit) {
        struct pcoord center = {navit.get_trans()->pro(), coordinate.x(), coordinate.y()};
        navit.set_center(&center, 1);
    });
}

void QNavitQuick_2::centerOnPosition() {
    postToNavit([](NavitInterface &navit) { navit.set_center_cursor_draw(); });
}
