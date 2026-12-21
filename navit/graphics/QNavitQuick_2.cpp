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

#include <glib.h>
#ifdef HAVE_UNISTD_H
#include <unistd.h>
#endif

#include "config.h"
#include "item.h" /* needs to be first, as attr.h depends on it */
#include "navit.h"

#include "callback.h"
#include "debug.h"
#include "event.h"

#include "point.h" /* needs to be before graphics.h */

#include "graphics.h"
#include "keys.h"
#include "plugin.h"
#include "window.h"

#include "bookmarks.h"

#if defined(WINDOWS) || defined(WIN32) || defined(HAVE_API_WIN32_CE)
#include <windows.h>
#endif
#include "QNavitQuick_2.h"
#include "graphics_qt.h"
#include "event_qt.h"
#include <QPainter>

QNavitQuick_2::QNavitQuick_2(QQuickItem *parent) : QQuickPaintedItem(parent) {
    setAcceptedMouseButtons(Qt::AllButtons);

    connect(this, &QNavitQuick_2::onResizeEvent, qt_timer, &QtGraphicsWorker::resizeEvent);
    connect(this, &QNavitQuick_2::onMapMove, qt_timer, &QtGraphicsWorker::mapMove);
    connect(this, &QNavitQuick_2::onZoomIn, qt_timer, &QtGraphicsWorker::zoomIn);
    connect(this, &QNavitQuick_2::onZoomOut, qt_timer, &QtGraphicsWorker::zoomOut);
    connect(this, &QNavitQuick_2::onZoomToRoute, qt_timer, &QtGraphicsWorker::zoomToRoute);
    connect(this, &QNavitQuick_2::onSetNumAttr, qt_timer, &QtGraphicsWorker::setNumAttr);
    connect(this, &QNavitQuick_2::onCenterOnPosition, qt_timer, &QtGraphicsWorker::centerOnPosition);
    connect(this, &QNavitQuick_2::onSetPitch, qt_timer, &QtGraphicsWorker::setPitch);
}

QNavitQuick_2::~QNavitQuick_2() { unregisterCallbacks(); }

void QNavitQuick_2::paint(QPainter *painter) {
    if (!m_graphics) return;

    const GraphicsFrame frame = m_graphics->frame();
    /* color background if any */
    if (frame.background.isValid()) painter->fillRect(boundingRect(), frame.background);

    painter->drawImage(m_moveX, m_moveY, frame.map);
    for (const GraphicsFrame::Overlay &overlay : frame.overlays) painter->drawImage(overlay.position, overlay.image);
}

void QNavitQuick_2::geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry) {
    QQuickPaintedItem::geometryChange(newGeometry, oldGeometry);
    if (newGeometry.size() != oldGeometry.size()) requestResize();
}

/**
 * @brief Tell Navit about the size of the map. The render thread changes its buffers, and draws the map again.
 */
void QNavitQuick_2::requestResize() {
    const QSize size = QSizeF(width(), height()).toSize();
    if (m_navitInstance && !size.isEmpty()) emit onResizeEvent(m_navitInstance, size.width(), size.height());
}

void QNavitQuick_2::mousePressEvent(QMouseEvent *event) {
    const int posX = qRound(event->position().x());
    const int posY = qRound(event->position().y());
    QPoint loc(posX, posY);
    if (event->button() == Qt::LeftButton) {
        m_originX = posX;
        m_originY = posY;
        emit leftButtonClicked(loc);
    }
    else if (event->button() == Qt::RightButton) {
        emit rightButtonClicked(loc);
    }
}

void QNavitQuick_2::mouseReleaseEvent(QMouseEvent *event) {
    if (event->button() == Qt::LeftButton) {
        mapMove(m_originX, m_originY, qRound(event->position().x()), qRound(event->position().y()));
    }
}

void QNavitQuick_2::mouseMoveEvent(QMouseEvent *event) {
    if (event->buttons() == Qt::LeftButton) {
        const int posX = qRound(event->position().x());
        const int posY = qRound(event->position().y());
        setFollowVehicle(false);
        if (event->modifiers() & Qt::ShiftModifier) {
            int pitch = qFloor((m_originY - posY) / 10);
            int orientation = m_orientation + (qFloor((posX - m_originX)) / 10);

            if (m_pitch + pitch < 0) {
                setPitch(0);
            }
            else if (m_pitch + pitch > 60) {
                setPitch(60);
            }
            else {
                setPitch(m_pitch + pitch);
            }

            setOrientation(orientation % 360);
        }
        else {
            m_moveX = posX - m_originX;
            m_moveY = posY - m_originY;
            update();
        }
        emit positionChanged(event);
    }
}

void QNavitQuick_2::wheelEvent(QWheelEvent *event) {
    if (event->angleDelta().y() > 0) {
        zoomInToPoint(2, event->position().x(), event->position().y());
    }
    else {
        zoomOutFromPoint(2, event->position().x(), event->position().y());
    }
}

void QNavitQuick_2::onMapUpdated(qlonglong scale) {
    m_moveX = 0;
    m_moveY = 0;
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
    emit onMapMove(m_navitInstance, QPoint(originX, originY), QPoint(destinationX, destinationY));
}

void QNavitQuick_2::zoomIn(int zoomLevel) { emit onZoomIn(m_navitInstance, zoomLevel, std::nullopt); }
void QNavitQuick_2::zoomOut(int zoomLevel) { emit onZoomOut(m_navitInstance, zoomLevel, std::nullopt); }

void QNavitQuick_2::zoomInToPoint(int zoomLevel, int x, int y) {
    emit onZoomIn(m_navitInstance, zoomLevel, QPoint(x, y));
}

void QNavitQuick_2::zoomOutFromPoint(int zoomLevel, int x, int y) {
    emit onZoomOut(m_navitInstance, zoomLevel, QPoint(x, y));
}
void QNavitQuick_2::zoomToRoute() { emit onZoomToRoute(m_navitInstance); }

void QNavitQuick_2::setNavitNumProperty(enum attr_type type, int value) {
    if (m_navitInstance) {
        emit onSetNumAttr(m_navitInstance, type, value);
    }
}

int QNavitQuick_2::getNavitNumProperty(enum attr_type type) {
    struct attr attr{};
    if (m_navitInstance) {
        m_navitInstance->getNavit().get_attr(type, &attr, nullptr);
    }
    return attr.u.num;
}

void QNavitQuick_2::setPitch(int pitch) {
    if (m_navitInstance) {
        emit onSetPitch(m_navitInstance, pitch);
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

void QNavitQuick_2::addBookmark(QString label, int x, int y) {
    if (m_navitInstance) NavitHelper::addBookmark(m_navitInstance->getNavit(), label, x, y);
}
NavitInstance *QNavitQuick_2::navitInstance() { return m_navitInstance; }

void QNavitQuick_2::unregisterCallbacks() {
    if (m_navitInstance) {
        /* the callbacks are called by the render thread */
        qt_event_run(
            [this] {
                for (struct callback *cb : std::as_const(m_callbacks)) m_navitInstance->getNavit().remove_callback(cb);
            },
            true);
    }
    for (struct callback *cb : std::as_const(m_callbacks)) callback_destroy(cb);
    m_callbacks.clear();
}

void QNavitQuick_2::setNavitInstance(NavitInstance *navit) {
    if (m_navitInstance == navit) return;
    if (m_navitInstance) {
        unregisterCallbacks();
        disconnect(m_navitInstance, nullptr, this, nullptr);
    }

    m_navitInstance = navit;
    m_graphics = navit ? static_cast<GraphicsQt *>(&navit->getGraphics()) : nullptr;
    if (m_navitInstance) {
        NavitInterface &navit_interface = m_navitInstance->getNavit();

        /* both are emitted from the render thread */
        connect(navit, &NavitInstance::mapUpdated, this, &QNavitQuick_2::onMapUpdated, Qt::QueuedConnection);
        connect(navit, &NavitInstance::overlayUpdated, this, [this] { update(); }, Qt::QueuedConnection);

        for (enum attr_type type : {attr_orientation, attr_follow_cursor, attr_tracking, attr_autozoom_active}) {
            m_callbacks.append(callback_new_attr_1(callback_cast(QNavitQuick_2::attributeCallbackHandler), type, this));
        }
        qt_event_run(
            [this, &navit_interface] {
                for (struct callback *cb : std::as_const(m_callbacks)) navit_interface.add_callback(cb);
            },
            true);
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
}

QString QNavitQuick_2::getAddress(int x, int y) {
    if (m_navitInstance) {
        coord c = NavitHelper::positionToCoord(m_navitInstance->getNavit(), x, y);
        return NavitHelper::getAddress(m_navitInstance->getNavit(), c);
    }
    return "";
}

void QNavitQuick_2::centerOnPosition() { emit onCenterOnPosition(m_navitInstance); }

void QNavitQuick_2::attributeCallbackHandler(QNavitQuick_2 *navitGraph, NavitHandle *this_, attr *attr) {
    navitGraph->attributeCallback(attr);
}
void QNavitQuick_2::attributeCallback(attr *attr) {
    /* called from the render thread */
    QMetaObject::invokeMethod(
        this, [this, type = attr->type, value = static_cast<int>(attr->u.num)] { setNavitProperty(type, value); });
}

void QNavitQuick_2::setNavitProperty(enum attr_type type, int value) {
    switch (type) {
        case attr_orientation:
            m_orientation = value;
            break;
        case attr_follow_cursor:
            m_followVehicle = value;
            break;
        case attr_tracking:
            m_tracking = value;
            break;
        case attr_autozoom_active:
            m_autoZoom = value;
            break;
        default:
            return;
    }
    emit propertiesChanged();
}
