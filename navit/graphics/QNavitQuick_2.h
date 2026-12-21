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

#ifndef QNAVITQUICK2_H
#define QNAVITQUICK2_H

#include <QColor>
#include <QtQuick/QQuickPaintedItem>
#include <QVariant>
#include <QVariantMap>
#include <QPointer>
#include <QtMath>
#include <optional>

#include <QThread>

#include "navit_wrapper.h"
extern "C" {
#include "config.h"
#include "item.h" /* needs to be first, as attr.h depends on it */
}

#include "graphics_qt.h"
#include "navitinstance.h"
#include "gui/navithelper.h"
#include "qtgraphicsworker.h"

class QNavitQuick_2 : public QQuickPaintedItem {
    Q_OBJECT
    Q_PROPERTY(int pitch MEMBER m_pitch WRITE setPitch NOTIFY propertiesChanged)
    Q_PROPERTY(bool autoZoom MEMBER m_autoZoom WRITE setAutozoom NOTIFY propertiesChanged)
    Q_PROPERTY(bool followVehicle MEMBER m_followVehicle WRITE setFollowVehicle NOTIFY propertiesChanged)
    Q_PROPERTY(bool tracking MEMBER m_tracking WRITE setTracking NOTIFY propertiesChanged)
    Q_PROPERTY(int orientation MEMBER m_orientation WRITE setOrientation NOTIFY propertiesChanged)
    Q_PROPERTY(int zoomLevel READ getZoomLevel NOTIFY zoomLevelChanged)
    Q_PROPERTY(NavitInstance *navit READ navitInstance WRITE setNavitInstance)

   public:
    void paint(QPainter *painter);
    QNavitQuick_2(QQuickItem *parent = nullptr);
    ~QNavitQuick_2() override;

    Q_INVOKABLE void zoomIn(int zoomLevel);
    Q_INVOKABLE void zoomOut(int zoomLevel);
    Q_INVOKABLE void zoomInToPoint(int zoomLevel, int x, int y);
    Q_INVOKABLE void zoomOutFromPoint(int zoomLevel, int x, int y);
    Q_INVOKABLE void zoomToRoute();
    Q_INVOKABLE void mapMove(int originX, int originY, int destinationX, int destinationY);
    /**
     * @brief Get the map coordinate that is shown at a position of the item
     */
    Q_INVOKABLE QPoint coordinateAt(int x, int y);
    Q_INVOKABLE void centerOnPosition();

    void setPitch(int pitch);
    void setAutozoom(bool autoZoom);
    void setFollowVehicle(bool followVehicle);
    void setTracking(bool tracking);
    void setOrientation(int orientation);
    NavitInstance *navitInstance();
    void setNavitInstance(NavitInstance *navit);
    int getZoomLevel() const { return m_zoomLevel; }

    static void attributeCallbackHandler(QNavitQuick_2 *navitGraph, NavitHandle *this_, attr *attr);
    void attributeCallback(attr *attr);

   protected:
    void geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;

   private:
    QPointer<GraphicsQt> m_graphics;
    QPointer<NavitInstance> m_navitInstance;
    QList<struct callback *> m_callbacks;
    int m_pitch = 0;
    bool m_autoZoom = false;
    bool m_followVehicle = false;
    bool m_tracking = false;
    int m_orientation = 0;
    int m_zoomLevel = 0;
    int m_moveX = 0;
    int m_moveY = 0;
    int m_originX = 0;
    int m_originY = 0;

    void setNavitNumProperty(enum attr_type type, int value);
    int getNavitNumProperty(enum attr_type type);
    void setNavitProperty(enum attr_type type, int value);
    void requestResize();
    void unregisterCallbacks();
   private slots:
    void onMapUpdated(qlonglong scale);
   signals:
    void leftButtonClicked(QPoint position);
    void rightButtonClicked(QPoint position);
    void positionChanged(QMouseEvent *mouse);
    void pressAndHold(QMouseEvent *mouse);
    void propertiesChanged();
    void zoomLevelChanged();

    void onResizeEvent(NavitInstance *navitInstance, int width, int height);
    void onMapMove(NavitInstance *navitInstance, QPoint origin, QPoint destination);
    void onZoomIn(NavitInstance *navitInstance, int zoomLevel, std::optional<QPoint> p);
    void onZoomOut(NavitInstance *navitInstance, int zoomLevel, std::optional<QPoint> p);
    void onZoomToRoute(NavitInstance *navitInstance);
    void onSetNumAttr(NavitInstance *navitInstance, int type, int value);
    void onSetPitch(NavitInstance *navitInstance, int pitch);
    void onCenterOnPosition(NavitInstance *navitInstance);
};

#endif
